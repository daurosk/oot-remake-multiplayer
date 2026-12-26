# Local co-op: 2 to 4 games on this PC from one start of "Start Squadala.bat", one per player, each with its own
# controller (docs/play-lan.md, "Two to four players on one PC"). Dot-sourced by play.ps1, which asks how many players
# (Read-KitLocalPlayers) after its update, then calls Start-KitLocalCoopV4 instead of starting one game (the 0.13 game's
# Start-KitLocalCoop went with design-longshot4-install I6; Add-KitLocalCoop and the v3 layouts are still here).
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
#    keyboard. A player's own choice in Multiplayer > Settings > Controls > Controller stays (coop-player.ini).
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
# The controller claim (design-local-coop-layouts phase 3): local-pads.ps1.
. (Join-Path $PSScriptRoot 'local-pads.ps1')
if (-not (Get-Command Get-KitMemoryProblem -ErrorAction SilentlyContinue)) { . (Join-Path $PSScriptRoot 'start-checks.ps1') }
# The game's own files that every game shares as they are (by name: the per-player text files the game writes beside
# its exe, coop-*.ini/.txt and the rest, stay each game's own).
$script:KitLocalLinkedPattern = '^(?i)(.+\.(exe|dll|bin|idx|png)|exefs_patches\.txt|longshot_title\.txt|coop-built-from\.txt)$'
# The folders a game does not start without (its files, the mods its built code needs).
$script:KitLocalDirsNeeded = @('romfs', 'mods')
$script:KitLocalKeys = @('LICHII_COOP_PAD', 'LICHII_COOP_KEYBOARD', 'LICHII_COOP_AIM_STICK', 'LICHII_COOP_COLOR')
# Every variable a game of the session starts with (Set-KitLocalEnvironment), put back after the starts.
$script:KitLocalRunKeys = $script:KitLocalKeys + @('OOT_COOP_LOCAL_HOST', 'HOS_WINDOW_NOACTIVATE', 'HOS_FULLSCREEN', 'HOS_FPS_MAX',
    'HOS_ASPECT', 'HOS_OUTPUT_RES', 'HOS_WINDOW_SIZE', 'HOS_FOV_DEFAULT', 'LONGSHOT_SET', 'HOS_COOP_WINDOW_RECT',
    'HOS_COOP_WINDOW_STATE', 'LICHII_COOP_VOICE', 'LICHII_COOP_MUSIC', 'RX_VK_TEST_VRAM_MB', 'OOT_COOP_VRAM_SHARE')
# LICHII_COOP_VOICE as this script found it (design-voice-linux P2): game 1 (and a split-screen game) keeps it, games
# 2..N start with off (voice only in game 1: this PC's one microphone, a remote voice heard once).
$script:KitLocalVoiceAtLoad = $env:LICHII_COOP_VOICE
# Which games of the session play the game's music (Get-KitLocalMusic, read with local_fps at each start): 'one' (game 1
# alone, the default) or 'all'. design-local-coop-music-0144 phase 2.
$script:KitLocalMusic = 'one'
# Row 325 is undone (owner, 2026-12-08: "make the default fov on local play be normal"): every game of a local co-op
# session starts at its player's own Field of view, as a game started alone (the kit sets neither HOS_FOV_DEFAULT nor a
# LONGSHOT_SET system/fov entry). HOS_FOV_DEFAULT stays in the run keys above, so no game inherits one from an older start.
# Longshot v4's Skip title screen (system/skip-title's skip_title_screen, off by default) decides at the game's start,
# before co-op runs (game/crates/longshot-game/src/runtime.rs arm_title_skip, which reads LONGSHOT_SET's run value
# before the settings file). A start that begins a session (local co-op, Host, Join) sets that one row off for the run,
# never written, so the title waits for the session as in 0.13.6 (design-longshot4-ui 0028). Only that row: the mod's
# other row (Skip opening) stays as the player set it (not HOS_SYSTEM_MODS_OFF, which would turn the whole mod off).
$script:KitSkipTitleOff = 'system/skip-title:skip_title_screen=0'
# LONGSHOT_SET as this script found it (the player's own entries are kept; ours are added to them).
$script:KitLocalListsAtLoad = @{ LONGSHOT_SET = $env:LONGSHOT_SET }

# (Add-KitEnvEntry: kit-paths.ps1, used by Start-KitV4Play too)

# The v4 run values a game of a co-op session starts with (local co-op, Host, Join): Skip title screen off for the run.
# Put back by the caller with the other run keys.
function Set-KitSessionLists {
    $env:LONGSHOT_SET = Add-KitEnvEntry $script:KitLocalListsAtLoad.LONGSHOT_SET $script:KitSkipTitleOff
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

# Is this a Longshot 4 kit (the 0.14 start, longshot-install.ps1 Get-SquadalaProgramSource: scripts\squadala-builders.json,
# or longshot4\Longshot.exe and its squadala-program.json)? Longshot 4 has no split screen (Start-KitLocalSplit is the 0.13 game's, patch 0047's views).
# (the same rule, read here: the hint at Start Squadala's start comes before longshot-install.ps1 is loaded)
function Test-KitLocalV4([string]$Kit) {
    if (-not $Kit) { return $false }
    # (the release's list, scripts\squadala-builders.json with a Windows program, comes first: a kit made with -Builders only)
    try {
        $list = Join-Path $Kit 'scripts\squadala-builders.json'
        if ((Test-Path -LiteralPath $list -PathType Leaf) -and "$(([System.IO.File]::ReadAllText($list) | ConvertFrom-Json).platforms.'windows-x64'.full.sha256)") { return $true }
    } catch { }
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
    return @(@((Get-KitLocalSetupPlan $Monitors $c -V4:$c.V4).Plan.Problems) + @(Get-KitLocalPadProblems $Players @($c.Pads) (Get-KitLocalPads $Kit)))
}

# The words for each local_layout (the setup window's list, the hint's "last setup").
$script:KitLocalLayoutWords = [ordered]@{
    auto = 'Auto: own monitor each if there are enough, else shared'
    monitors = 'One monitor each (full screen or window per player)'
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
        Monitors = @($c.Monitors); MonitorIds = @($c.MonitorIds); Full = @($c.Full); Share = $(if ($c.Share) { $c.Share } else { 'side' }); Fit = $(if ($c.Fit) { $c.Fit } else { 'fill' }); Looks = $looks
        Pads = @($c.Pads) }
}

# The window's Start: every key into the kit's coop-options.ini (local_players, local_split (not on Longshot 4: it has
# no split screen, the key stays as it is), local_layout, local_monitors (+ local_monitor_ids), local_share, local_fit). The looks, this start
# ($script:KitLocalSetupLooks; '' = keep): player 1's colour is the kit's own color (the file the game's look row writes
# for game 1, coop_title.cpp LookFile) and LICHII_COOP_COLOR (play.ps1 read it before; the start hands it to game 1);
# player 1's name: Set-KitLocalPlayer1Name at the start; players 2-4: Write-KitLocalPlayer.
# '' = saved, else why not (nothing written: Read-KitLocalIniFile / Write-KitLocalIniFile).
function Save-KitLocalSetup([string]$Kit, [hashtable]$Choice) {
    $file = Join-Path $Kit 'coop-options.ini'
    $script:KitLocalSetupLooks = @($Choice.Looks)
    $c1 = "$((Get-KitLocalSetupLook 1).Color)"
    if ($c1) { $env:LICHII_COOP_COLOR = $c1 }   # (this start's, saved or not)
    $read = Read-KitLocalIniFile $file
    if ($read.Error) { return $read.Error }
    $text = $read.Text
    $mon = @($Choice.Monitors | ForEach-Object { "$_".Trim() })
    while ($mon.Count -and -not $mon[-1]) { $mon = @($mon | Select-Object -First ($mon.Count - 1)) }
    $set = @(, @('local_players', "$($Choice.Players)"))
    if (-not (Test-KitLocalV4 $Kit)) { $set += , @('local_split', $(if ($Choice.Split) { 'on' } else { 'off' })) }
    $set += @(@('local_layout', "$($Choice.Layout)"), @('local_monitors', ($mon -join ',')), @('local_share', "$($Choice.Share)"), @('local_fit', "$($Choice.Fit)"))
    # (local_monitor_ids: each chosen monitor's identity beside its entry; a caller without MonitorIds writes none, so an
    # old id never stays with a new choice)
    $set += , @('local_monitor_ids', (ConvertTo-KitLocalMonitorIds $mon @($Choice.MonitorIds)))
    if ($Choice.ContainsKey('Full')) {   # (local_full, positional as local_monitors; a caller without Full keeps the file's)
        $fl = @($Choice.Full | ForEach-Object { "$_".Trim().ToLowerInvariant() })
        while ($fl.Count -and -not $fl[-1]) { $fl = @($fl | Select-Object -First ($fl.Count - 1)) }
        $set += , @('local_full', ($fl -join ','))
    }
    if ($Choice.ContainsKey('Pads')) { $set += , @('local_pads', (@($Choice.Pads | Select-Object -First ([int]$Choice.Players) | ForEach-Object { "$_".Trim() }) -join ',')) }   # (local-pads.ps1)
    if ($c1) { $set += , @('color', $c1) }
    foreach ($kv in $set) { $text = Set-KitLocalIniValue $text $kv[0] $kv[1] -Spaced }
    return (Write-KitLocalIniFile $file $text)
}

# ---- Named setups (design-local-display-361 row R4, issue #361: "Desk", "TV"...) ----
# Up to $script:KitLocalPresetMax setups the setup window's "Save as" keeps in the kit's coop-options.ini, one line each:
#   local_preset_N = Desk | players=2 | split=off | layout=monitors | monitors=\\.\DISPLAY1,\\.\DISPLAY2 | share=side | fit=fill | pads= | full=window | ids=...
# (N = 1..3; the keys as Save-KitLocalSetup's local_* keys; a key it does not know is skipped, so a later kit may add one).
# Nothing is written until a player presses Save as; the last setup (local_layout..., the hint's L) stays what Start
# saves, as before. Looks (names, tunics) are not part of a setup: each player keeps their own.
$script:KitLocalPresetMax = 3

# A setup's name as kept: letters, digits, space, - _ . (no | # ; =: the line's own marks), at most 20; '' = none.
function Get-KitLocalPresetName([string]$Name) {
    $n = (("$Name" -replace '[^\p{L}\p{N} _\-\.]', '') -replace '\s+', ' ').Trim()
    if ($n.Length -gt 20) { $n = $n.Substring(0, 20).Trim() }
    return $n
}

# The line's value for $Choice (@{ Players; Split; Layout; Monitors; Share; Fit; Pads }, the window's) named $Name.
function ConvertTo-KitLocalPresetLine([string]$Name, [hashtable]$Choice) {
    $n = [Math]::Min(4, [Math]::Max(2, [int]$Choice.Players))
    $mon = @(@($Choice.Monitors) | Select-Object -First $n | ForEach-Object { "$_".Trim() })
    while ($mon.Count -and -not $mon[-1]) { $mon = @($mon | Select-Object -First ($mon.Count - 1)) }
    $parts = @((Get-KitLocalPresetName $Name), "players=$n", "split=$(if ($Choice.Split) { 'on' } else { 'off' })", "layout=$("$($Choice.Layout)".ToLowerInvariant())",
        "monitors=$($mon -join ',')", "share=$("$($Choice.Share)".ToLowerInvariant())", "fit=$("$($Choice.Fit)".ToLowerInvariant())")
    if ($Choice.ContainsKey('Full')) { $fl = @(@($Choice.Full) | Select-Object -First $n | ForEach-Object { "$_".Trim().ToLowerInvariant() }); while ($fl.Count -and -not $fl[-1]) { $fl = @($fl | Select-Object -First ($fl.Count - 1)) }; $parts += "full=$($fl -join ',')" }
    if ($Choice.ContainsKey('Pads')) { $parts += "pads=$((@($Choice.Pads) | Select-Object -First $n | ForEach-Object { "$_".Trim() }) -join ',')" }
    $ids = ConvertTo-KitLocalMonitorIds $mon @(@($Choice.MonitorIds) | Select-Object -First $n)   # (each chosen monitor's identity, local_monitor_ids' form)
    if ($ids) { $parts += "ids=$ids" }
    return ($parts -join ' | ')
}

# A line's setup: @{ Name; Choice = @{ Players; Split; Layout; Monitors; Share; Fit; Pads } }, $null when it is not one
# (no name, players not 2-4, a layout this kit does not have). A share or fit it does not know: the window's default.
function ConvertFrom-KitLocalPresetLine([string]$Line) {
    $parts = @("$Line" -split '\|' | ForEach-Object { $_.Trim() })
    $name = Get-KitLocalPresetName $parts[0]
    if (-not $name -or $name -ne $parts[0]) { return $null }
    $kv = @{}
    foreach ($p in @($parts | Select-Object -Skip 1)) { $eq = $p.IndexOf('='); if ($eq -gt 0) { $kv[$p.Substring(0, $eq).Trim().ToLowerInvariant()] = $p.Substring($eq + 1).Trim() } }
    if ("$($kv['players'])" -notmatch '^[2-4]$') { return $null }
    $layout = "$($kv['layout'])".ToLowerInvariant()
    if (-not $script:KitLocalLayoutWords.Contains($layout)) { return $null }
    $share = "$($kv['share'])".ToLowerInvariant(); if ($share -notin @('side', 'stacked', 'quarters')) { $share = 'side' }
    $fit = "$($kv['fit'])".ToLowerInvariant(); if ($fit -notin @('fill', '16:9')) { $fit = 'fill' }
    $mon = @(("$($kv['monitors'])" -split ',') | ForEach-Object { $_.Trim() })
    while ($mon.Count -and -not $mon[-1]) { $mon = @($mon | Select-Object -First ($mon.Count - 1)) }
    $c = @{ Players = [int]$kv['players']; Split = ("$($kv['split'])" -ieq 'on'); Layout = $layout; Monitors = $mon; Share = $share; Fit = $fit }
    $c.Full = @(("$($kv['full'])" -split ',') | ForEach-Object { $v = $_.Trim().ToLowerInvariant(); if ($v -in @('full', 'window')) { $v } else { '' } })   # (none: auto, a setup saved before local_full)
    while ($c.Full.Count -and -not $c.Full[-1]) { $c.Full = @($c.Full | Select-Object -First ($c.Full.Count - 1)) }
    if ($kv.ContainsKey('pads')) { $c.Pads = @(("$($kv['pads'])" -split ',') | ForEach-Object { $_.Trim() }) }
    $c.MonitorIds = @(ConvertFrom-KitLocalMonitorIds "$($kv['ids'])" $mon)
    return @{ Name = $name; Choice = $c }
}

# The kit's named setups, slot order: @(@{ Slot (1..3); Name; Choice }). A line that is not a setup is left out (and its
# slot is free for the next Save as).
function Get-KitLocalPresets([string]$Kit) {
    $text = ''
    if ($Kit) { try { $text = [System.IO.File]::ReadAllText((Join-Path $Kit 'coop-options.ini')) } catch { } }
    $out = @()
    for ($i = 1; $i -le $script:KitLocalPresetMax; $i++) {
        $p = ConvertFrom-KitLocalPresetLine (Get-KitLocalIniValue $text "local_preset_$i")
        if ($p) { $out += , @{ Slot = $i; Name = $p.Name; Choice = $p.Choice } }
    }
    return $out   # (callers: @(Get-KitLocalPresets ...))
}

# The named setup $Name (any case), $null when the kit has none by that name.
function Find-KitLocalPreset([string]$Kit, [string]$Name) {
    $n = Get-KitLocalPresetName $Name
    if (-not $n) { return $null }
    foreach ($p in @(Get-KitLocalPresets $Kit)) { if ($p.Name -ieq $n) { return $p } }
    return $null
}

# Save as: $Choice kept as $Name. The same name (any case) is replaced; else the first free slot; all 3 taken: nothing
# is written (the window says Delete one, or use a saved name). Only that one line is written. @{ Slot; Name; Error ('' = saved) }.
# coop-options.ini not readable or not writable: Error says why, Slot 0, the file as it was.
function Save-KitLocalPreset([string]$Kit, [string]$Name, [hashtable]$Choice) {
    $n = Get-KitLocalPresetName $Name
    if (-not $n) { return @{ Slot = 0; Name = ''; Error = 'Type a name for this setup first (letters, digits, spaces).' } }
    $have = @(Get-KitLocalPresets $Kit)
    $slot = 0
    foreach ($p in $have) { if ($p.Name -ieq $n) { $slot = $p.Slot } }
    if (-not $slot) { for ($i = 1; $i -le $script:KitLocalPresetMax -and -not $slot; $i++) { if (-not @($have | Where-Object { $_.Slot -eq $i })) { $slot = $i } } }
    if (-not $slot) { return @{ Slot = 0; Name = $n; Error = "$($script:KitLocalPresetMax) setups are saved already: Delete one, or Save as one of their names to replace it." } }
    $file = Join-Path $Kit 'coop-options.ini'
    $read = Read-KitLocalIniFile $file
    $err = $read.Error
    if (-not $err) { $err = Write-KitLocalIniFile $file (Set-KitLocalIniValue $read.Text "local_preset_$slot" (ConvertTo-KitLocalPresetLine $n $Choice) -Spaced) }
    if ($err) { return @{ Slot = 0; Name = $n; Error = $err } }
    return @{ Slot = $slot; Name = $n; Error = '' }
}

# Delete: the named setup's line taken out of coop-options.ini (every other line as it was). @{ Removed; Name; Error }:
# Removed when its line went; none by that name: neither; the file not readable or not writable: Error, the file as it was.
function Remove-KitLocalPreset([string]$Kit, [string]$Name) {
    $file = Join-Path $Kit 'coop-options.ini'
    $read = Read-KitLocalIniFile $file   # (first: a file that cannot be read lists no setups, which is not "none by that name")
    if ($read.Error) { return @{ Removed = $false; Name = ''; Error = $read.Error } }
    $p = Find-KitLocalPreset $Kit $Name
    if (-not $p) { return @{ Removed = $false; Name = ''; Error = '' } }
    $keep = @(($read.Text -split "`r?`n") | Where-Object { $t = $_.Trim(); -not ($t -notmatch '^[#;]' -and $t -match "^local_preset_$($p.Slot)\s*=") })
    $err = Write-KitLocalIniFile $file ($keep -join "`r`n")
    return @{ Removed = -not $err; Name = $p.Name; Error = $err }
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
# The file not readable or not writable: one console line, the file as it was (game 1 keeps its own name).
function Set-KitLocalPlayer1Name([string]$CoopIni) {
    $name = (Get-KitLocalSetupLook 1).Name
    if (-not $name -or -not $CoopIni) { return }
    $read = Read-KitLocalIniFile $CoopIni
    $err = $read.Error
    if (-not $err) { $err = Write-KitLocalIniFile $CoopIni (Set-KitLocalIniValue $read.Text 'name' $name -Spaced) }
    if ($err) { Write-Host "Player 1's name '$name' was not saved: $err" -ForegroundColor Yellow }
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
            $read = Read-KitLocalIniFile $file
            $err = $read.Error
            if (-not $err) { $err = Write-KitLocalIniFile $file (Set-KitLocalIniValue $read.Text 'local_players' "$($a.Players)" -Spaced) }
            if ($err) { Write-Host "The answer was not saved for the next start: $err" -ForegroundColor Yellow }
        }
        if ($a.Players -gt 1) { Write-Host "Starting $($a.Players) games (local co-op)." } else { Write-Host 'Starting 1 game (just you).' }
        return $a.Players
    }
    if (-not $choice -or [int]$choice.Players -lt 2) { Write-Host 'Starting 1 game (just you).'; return 1 }
    $err = Save-KitLocalSetup $Kit $choice
    if ($err) { Write-Host "This setup was not saved, so L at the next start does not have it: $err" -ForegroundColor Yellow }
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
# A kit file the player keeps (coop-options.ini, a game's coop.ini or coop-player.ini), read before one change to it:
# @{ Text ('' when there is no file); Error }. A file that is there but cannot be read (open in another program, no
# right to read it) gives Error, and the caller then writes NOTHING: writing only the new lines would lose every other
# setting in it (the name, the colour, the last setup).
function Read-KitLocalIniFile([string]$File) {
    if (-not (Test-Path -LiteralPath $File -PathType Leaf)) { return @{ Text = ''; Error = '' } }
    try { return @{ Text = [System.IO.File]::ReadAllText($File); Error = '' } }
    catch { return @{ Text = ''; Error = "$(Split-Path -Leaf $File) could not be read ($(Get-KitLocalIoWhy $_)), so nothing was changed in it. Is it open in another program?" } }
}

# The file written ('' = done, else why not; the file is then as it was). Never throws: the setup window's buttons call it.
function Write-KitLocalIniFile([string]$File, [string]$Text) {
    try { [System.IO.File]::WriteAllText($File, $Text); return '' }
    catch { return "$(Split-Path -Leaf $File) could not be saved ($(Get-KitLocalIoWhy $_)). Is the kit folder read-only, or the file open in another program?" }
}

# The .NET reason itself ('Access to the path ... is denied.'), not PowerShell's 'Exception calling "WriteAllText" ...' around it.
function Get-KitLocalIoWhy($Record) {
    $e = $Record.Exception
    if ($e.InnerException) { $e = $e.InnerException }
    return $e.Message
}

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

# Which games of a local session play the game's music: coop-options.ini local_music = all (every game, as before
# 0.15.0), else 'one' (the default, and any other value): game 1 alone, games 2..N start with LICHII_COOP_MUSIC=off
# (patch-v4 0064); every game plays its sound effects either way. design-local-coop-music-0144 phase 2.
function Get-KitLocalMusic([string]$Kit) {
    $text = ''
    try { $text = [System.IO.File]::ReadAllText((Join-Path $Kit 'coop-options.ini')) } catch { }
    if ((Get-KitLocalIniValue $text 'local_music') -ieq 'all') { return 'all' }
    return 'one'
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
# window, camera and cap are play --set run settings, Get-KitV4LocalSet, kept over Longshot's own restart as LONGSHOT_KEEP).
function Write-KitLocalPlayer([string]$Inst, [string]$Kit, [int]$Player, [int]$Port, [string]$Password, [int]$Fps, [switch]$V4, [int]$Pad = -1) {
    New-Item -ItemType Directory -Force -Path $Inst | Out-Null
    $ini = Join-Path $Inst 'coop.ini'
    # (a file that is there but cannot be read: stop here, never write it without its name and look; Read-KitLocalIniFile)
    $read = Read-KitLocalIniFile $ini
    if ($read.Error) { throw "Player $($Player): $($read.Error)" }
    $before = $read.Text
    $name = Get-KitLocalIniValue $before 'name'
    $want = Get-KitLocalSetupLook $Player   # (the setup window's, this start)
    if ($want.Name) { $name = $want.Name }
    if (-not $name) { $name = "Player $Player" }
    $look = @(($before -split "`r?`n") | Where-Object { $_ -match '^\s*(color|look_[a-z_]+)\s*=' })
    $text = "# Local co-op (Start Squadala, scripts\local-coop.ps1): player $Player of this PC, written at each start.`r`n" +
        "server = 127.0.0.1`r`nport = $Port`r`nname = $name`r`npassword = $Password`r`n" + $(if ($look) { ($look -join "`r`n") + "`r`n" } else { '' })
    [System.IO.File]::WriteAllText($ini, $text)

    $own = Join-Path $Inst 'coop-player.ini'
    $read = Read-KitLocalIniFile $own
    if ($read.Error) { throw "Player $($Player): $($read.Error)" }
    $mine = $read.Text
    if (-not $mine) {
        $mine = "# This player's own co-op settings (controller, keyboard, look) on a PC where several games share one kit.`r`n" +
            "# Everything else is in the kit's coop-options.ini. Written by the game.`r`n"
    }
    # (-Pad: the controller claimed for this player at this start, Lock-KitLocalPads: 0 = none; -1 = the player's own, else N)
    if ($Pad -ge 0) { $mine = Set-KitLocalIniValue $mine 'LICHII_COOP_PAD' $(if ($Pad -eq 0) { 'none' } else { "$Pad" }) }
    elseif (-not (Get-KitLocalIniValue $mine 'LICHII_COOP_PAD')) { $mine = Set-KitLocalIniValue $mine 'LICHII_COOP_PAD' "$Player" }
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
    $read = Read-KitLocalIniFile $ls
    if ($read.Error) { throw "Player $($Player): $($read.Error)" }
    $o = $read.Text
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
    // (row 1507: every top-level window of the process in z-order, "handle|class|visible 1/0|owned 1/0|disabled 1/0")
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "GetClassNameW")] static extern int ClassName(IntPtr h, System.Text.StringBuilder s, int n);
    [DllImport("user32.dll", EntryPoint = "GetWindowLongW")] static extern int StyleOf(IntPtr h, int index);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "GetWindowTextW")] static extern int TextOf(IntPtr h, System.Text.StringBuilder s, int n);
    public static string Title(IntPtr h) { System.Text.StringBuilder s = new System.Text.StringBuilder(256); TextOf(h, s, s.Capacity); return s.ToString(); }
    public static string[] WindowsOf(uint pid) {
        System.Collections.Generic.List<string> list = new System.Collections.Generic.List<string>();
        EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p);
            if (p == pid) {
                System.Text.StringBuilder cls = new System.Text.StringBuilder(128); ClassName(h, cls, cls.Capacity);
                list.Add(string.Join("|", new string[] { h.ToInt64().ToString(), cls.ToString().Replace("|", " "), IsWindowVisible(h) ? "1" : "0",
                    GetWindow(h, 4) != IntPtr.Zero ? "1" : "0", (StyleOf(h, -16) & 0x08000000) != 0 ? "1" : "0" }));
            }
            return true; }, IntPtr.Zero);
        return list.ToArray();
    }
    // (the window's close button: WM_CLOSE posted. 0 when posted, else Windows' error, at least 1)
    [DllImport("user32.dll", EntryPoint = "PostMessageW", SetLastError = true)] static extern bool PostClose(IntPtr h, uint msg, IntPtr w, IntPtr l);
    public static int Close(IntPtr h) { return PostClose(h, 0x0010, IntPtr.Zero, IntPtr.Zero) ? 0 : Math.Max(1, Marshal.GetLastWin32Error()); }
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
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct DisplayDevice {
        public int Size;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 32)] public string Name;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Text;
        public int Flags;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Id;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)] public string Key;
    }
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "EnumDisplayDevicesW")] static extern bool EnumDisplayDevices(string device, uint n, ref DisplayDevice dd, uint flags);
    // (a monitor's identity: the device interface path of the first monitor of its device name (EDD_GET_DEVICE_INTERFACE_NAME),
    // as patch-v4 0049's window-now.txt monitor_id and Longshot's own full-screen row name it; '' when Windows gives none)
    static string MonitorId(string device) {
        if (string.IsNullOrEmpty(device)) return "";
        DisplayDevice dd = new DisplayDevice(); dd.Size = Marshal.SizeOf(typeof(DisplayDevice));
        try { return EnumDisplayDevices(device, 0, ref dd, 1) && dd.Id != null ? dd.Id : ""; } catch (Exception) { return ""; }
    }
    // (every monitor, physical pixels: "l|t|r|b|work l|t|r|b|dpi|primary 1/0|device name (\\.\DISPLAYn)|id (MonitorId)")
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
                        ((mi.Flags & 1) != 0 ? "1" : "0"), mi.Device ?? "", MonitorId(mi.Device).Replace("|", " ") }));
                }
                return true;
            }, IntPtr.Zero);
            return list.ToArray();
        } finally { Back(o); }
    }
    // (the game's own Fullscreen request: WM_APP + 7, wParam 1 = full screen, 0 = window; v4 host/display.c:898, v3 display.c:577)
    public static bool FullScreen(IntPtr h, bool on) { return PostMessage(h, 0x8000 + 7, new IntPtr(on ? 1 : 0), IntPtr.Zero); }
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern IntPtr GetProp(IntPtr h, string name);
    // (the game's full screen is shown: no caption (plain) OR the window property "Longshot.FramedFullscreen" (framed: the
    // caption's style bits stay, the frame has no area; the game removes the property when it leaves full screen). The
    // game's own rule: Longshot host/fullscreen_style.h hos_fullscreen_shown + HOS_FS_FRAMED_PROP. No window: false.)
    public static bool FullScreenShown(IntPtr h) {
        if (h == IntPtr.Zero) return false;
        return (GetWindowLong(h, -16) & 0x00C00000) == 0 || GetProp(h, "Longshot.FramedFullscreen") != IntPtr.Zero;
    }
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
# Every monitor, ordered left to right, then top to bottom ("monitor 1..M"): @{ Index; Name (\\.\DISPLAYn); Id (its
# identity, KitLocalWin32.MonitorId: kept when it is replugged or renumbered; '' none); Rect and Work ([left, top, right,
# bottom], physical pixels); Dpi; Primary }. Windows not asked: the primary's work area, 96 dpi.
function Get-KitLocalMonitors {
    $out = @()
    try {
        Initialize-KitLocalWin32
        foreach ($l in @([KitLocalWin32]::Monitors())) {
            $f = "$l" -split '\|'
            if ($f.Count -lt 11) { continue }
            $n = @($f[0..9] | ForEach-Object { [int]$_ })
            if ($n[2] -le $n[0] -or $n[3] -le $n[1]) { continue }
            $out += , @{ Name = $f[10]; Id = $(if ($f.Count -ge 12) { ConvertTo-KitLocalMonitorId $f[11] } else { '' }); Rect = @($n[0..3]); Work = @($n[4..7]); Dpi = $(if ($n[8] -gt 0) { $n[8] } else { 96 }); Primary = ($n[9] -ne 0) }
        }
    } catch { }
    if (-not $out) { $w = Get-KitLocalWorkArea; $out = @(@{ Name = ''; Id = ''; Rect = $w; Work = $w; Dpi = 96; Primary = $true }) }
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
    # (local_full, positional like local_monitors: full | window | '' = auto; a word not known is said by Get-KitLocalPlan)
    $full = @(("$(Get-KitLocalIniValue $text 'local_full')" -split ',') | ForEach-Object { $_.Trim().ToLowerInvariant() })
    while ($full.Count -and -not $full[-1]) { $full = @($full | Select-Object -First ($full.Count - 1)) }
    return @{
        Layout = "$(Get-KitLocalIniValue $text 'local_layout')".ToLowerInvariant()
        Monitors = $mon
        MonitorIds = @(ConvertFrom-KitLocalMonitorIds "$(Get-KitLocalIniValue $text 'local_monitor_ids')" $mon)
        Full = $full
        Share = "$(Get-KitLocalIniValue $text 'local_share')".ToLowerInvariant()
        Fit = "$(Get-KitLocalIniValue $text 'local_fit')".ToLowerInvariant()
        Pads = @(("$(Get-KitLocalIniValue $text 'local_pads')" -split ',') | ForEach-Object { $_.Trim() } | Where-Object { $_ -ne $null })   # (positional, local-pads.ps1)
    }
}

# A monitor of $Monitors named by $Spec: its device name (\\.\DISPLAY2 or DISPLAY2), else its number 1..M; $null.
# $Id (local_monitor_ids, phase 2 of design-local-coop-remember-0143): the monitor with that identity first, wherever
# Windows numbers it now. An id no monitor has while Windows gives ids = not connected ($null: never guessed by name,
# Longshot's own rule); an id two monitors have is not used (the name, as before).
function Find-KitLocalMonitor([object[]]$Monitors, [string]$Spec, [string]$Id = '') {
    $s = "$Spec".Trim()
    if (-not $s) { return $null }
    $want = ConvertTo-KitLocalMonitorId $Id
    if ($want -and @(@($Monitors) | Where-Object { $_.Id }).Count) {
        $hits = @(@($Monitors) | Where-Object { $_.Id -and (ConvertTo-KitLocalMonitorId $_.Id) -ieq $want })
        if ($hits.Count -eq 1) { return $hits[0] }
        if ($hits.Count -eq 0) { return $null }
    }
    $bare = $s -replace '^\\\\\.\\', ''
    foreach ($m in $Monitors) { if ($m.Name -and ($m.Name -replace '^\\\\\.\\', '') -ieq $bare) { return $m } }
    if ($s -match '^\d+$' -and [int]$s -ge 1 -and [int]$s -le $Monitors.Count) { return $Monitors[[int]$s - 1] }
    return $null
}

# A monitor identity as compared: trimmed; '' when it has a control character (hos_monitor_copy_id's rule). Compared
# without case (-ieq). Pure.
function ConvertTo-KitLocalMonitorId([string]$Id) {
    $t = "$Id".Trim()
    if ($t -match '[\x00-\x1f\x7f]') { return '' }
    return $t
}

# local_monitor_ids's value for $Monitors (each player's local_monitors entry) and $Ids (each one's identity): per player
# "<entry>+<id>", each part URI-escaped (an id has # and ; that an ini value would cut), '' when it has none. The entry is
# kept with its id, so a local_monitors changed by something that does not write ids (Linux, a hand edit) is never
# matched with an old id. Pure.
function ConvertTo-KitLocalMonitorIds([object[]]$Monitors, [object[]]$Ids) {
    $Monitors = @($Monitors); $Ids = @($Ids)
    $out = @(for ($i = 0; $i -lt $Monitors.Count; $i++) {
        $s = "$($Monitors[$i])".Trim()
        $id = if ($Ids.Count -gt $i) { ConvertTo-KitLocalMonitorId "$($Ids[$i])" } else { '' }
        if ($s -and $id) { "$([uri]::EscapeDataString($s))+$([uri]::EscapeDataString($id))" } else { '' }
    })
    while ($out.Count -and -not $out[-1]) { $out = @($out | Select-Object -First ($out.Count - 1)) }
    return ($out -join ',')
}

# local_monitor_ids's $Text -> each player's identity for $Monitors (local_monitors' entries, positional); '' where none
# or where its entry is not that player's local_monitors entry any more. Pure.
function ConvertFrom-KitLocalMonitorIds([string]$Text, [object[]]$Monitors) {
    $Monitors = @($Monitors)
    $parts = @("$Text" -split ',')
    $out = @(for ($i = 0; $i -lt $Monitors.Count; $i++) {
        $id = ''
        $p = if ($parts.Count -gt $i) { "$($parts[$i])".Trim() } else { '' }
        $plus = $p.IndexOf('+')
        if ($plus -gt 0) {
            try {
                $s = [uri]::UnescapeDataString($p.Substring(0, $plus))
                if ($s.Trim() -ieq "$($Monitors[$i])".Trim()) { $id = ConvertTo-KitLocalMonitorId ([uri]::UnescapeDataString($p.Substring($plus + 1))) }
            } catch { $id = '' }
        }
        $id
    })
    return $out   # (callers: @(ConvertFrom-KitLocalMonitorIds ...))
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
# local_monitors says), monitors (own monitor each, full screen unless local_full says window), auto (monitors when
# there are enough, else shared), free (no place, no shape). local_monitors: each player's monitor by device name or
# number. local_full: each player's full | window | '' (auto) when alone on a monitor. local_share: how 2+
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
    $specIds = @($Choice.MonitorIds)
    # (local_full: each player's screen when alone on a monitor; '' = auto: full screen under monitors/auto, as before)
    $specsFull = @($Choice.Full)
    $want = @(for ($p = 1; $p -le $Players; $p++) {
        $v = if ($specsFull.Count -ge $p) { "$($specsFull[$p - 1])".Trim().ToLowerInvariant() } else { '' }
        if ($v -and $v -notin @('full', 'window')) { $notes += "local_full = $v for player $p is not known (full, window or empty): auto."; $v = '' }
        $v
    })
    $on = @(); $named = @()   # ($named: the setup names this player's monitor (local_monitors) and it is connected)
    for ($p = 1; $p -le $Players; $p++) {
        $spec = if ($specs.Count -ge $p) { "$($specs[$p - 1])" } else { '' }
        $m = $null
        if ($spec) {
            $m = Find-KitLocalMonitor $Monitors $spec $(if ($specIds.Count -ge $p) { "$($specIds[$p - 1])" } else { '' })
            if (-not $m) { $problems += "Player $p's monitor $spec (local_monitors) is not connected: player $p is on another monitor." }
        }
        $named += [bool]$m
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
        $alone = $ps.Count -eq 1
        $rects = @()
        if ($layout -eq 'free') {
            $rects = New-Object object[] $ps.Count
        } elseif ($alone) {
            $rects = @(, @($wk[0], $wk[1], ($wk[2] - $wk[0]), ($wk[3] - $wk[1])))   # (full screen or a window filling the work area)
        } else {
            $shape = if ($own) { $share } else { $layout }
            $g = Get-KitLocalGrid $wk $ps.Count $shape
            if ($g[2] -ne $shape) { $notes += "$(Get-KitLocalMonitorLabel $m): $($ps.Count) windows top and bottom would be too thin or too wide; they go $($words[$g[2]])." }
            $rects = Get-KitLocalRects $wk $ps.Count $shape
            if ($own) { $shared += "players $($ps -join ' and ') share $(Get-KitLocalMonitorLabel $m) $($words[$g[2]])" }
            $fw = @($ps | Where-Object { $want[$_ - 1] -eq 'full' })   # (two games cannot both be full screen on one monitor: one Note per monitor)
            if ($fw.Count -gt 1) { $notes += "Players $($fw -join ' and ') full screen: they share $(Get-KitLocalMonitorLabel $m); they stay windows there." }
            elseif ($fw.Count -eq 1) { $notes += "Player $($fw[0]) full screen: shares $(Get-KitLocalMonitorLabel $m); stays a window there." }
        }
        for ($j = 0; $j -lt $ps.Count; $j++) {
            $w = $want[$ps[$j] - 1]
            $full = $layout -ne 'free' -and $alone -and (($w -eq 'full') -or ($w -eq '' -and $own))
            $slots[$ps[$j] - 1] = @{ Player = $ps[$j]; Monitor = $m.Index; Name = $m.Name; Rect = $rects[$j]; Full = $full; Dpi = $m.Dpi; Screen = $scr; Named = $named[$ps[$j] - 1] }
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
function Get-KitLocalLayout([int]$Count, [int[]]$Work = $null, [string]$Kit = '', [object[]]$Monitors = $null, [string[]]$Profiles = $null, [switch]$Forget) {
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
    # (window memory: each slot's key, and the remembered place of a seat of $Profiles, Set-KitLocalOwnPlaces; $Forget:
    # Place the windows, the setup's places again)
    if (-not $Work) { Set-KitLocalOwnPlaces $layout $Profiles -Forget:$Forget }
    if ($Kit) { Write-KitLocalPlan $Kit $layout }
    return $layout
}

# ---- Window memory (design-local-coop-remember-0143 phase 1, patch-v4 0049) ----
# A local co-op game (HOS_COOP_WINDOW_STATE, Set-KitLocalEnvironment -ProfileDir: launcher starts only) writes its window's
# own state to <profile>\squadala\window-now.txt (rect, full, monitor_id, monitor_rect, dpi) when the player ends a move
# or resize, at each full-screen change and at its close. At the next layout of that seat (a start, Start missing games,
# Place the windows) the launcher folds it into the seat's window-places.txt under the plan slot it was started in
# (run-shape.txt slot=), then the slot the plan gives the player now takes the remembered place when it is there and
# usable (Set-KitLocalOwnPlaces, the one insertion point in Get-KitLocalLayout). A window left at its slot's own place
# (WM_CLOSE always writes) forgets the slot's entry instead. The player's Place the windows forgets it too.
# Phase 1 knows a monitor by its rect (monitor_rect); monitor ids come in phase 2.
$script:KitLocalPlaceNowFile = 'window-now.txt'
$script:KitLocalPlacesFile = 'window-places.txt'
$script:KitLocalPlacesMax = 8          # (entries a seat keeps, newest first: one per slot)
$script:KitLocalPlaceSlack = 8         # (px: a window the launcher placed that came out a few pixels off is at its slot's place)
$script:KitLocalPlaceOnScreen = 100    # (px: at least this much of a place, each way, on its monitor's work area to be used)

function Get-KitLocalPlaceFile([string]$Profile, [string]$Name) { return (Join-Path (Join-Path $Profile 'squadala') $Name) }

# "x,y,w,h" -> four ints (w and h 64..32767, as the patch's hos_coop_window_rect), else $null. Pure.
function ConvertFrom-KitLocalRectText([string]$Text) {
    if ("$Text" -notmatch '^\s*(-?\d+)\s*,\s*(-?\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*$') { return $null }
    $r = @([int]$Matches[1], [int]$Matches[2], [int]$Matches[3], [int]$Matches[4])
    if ($r[2] -lt 64 -or $r[3] -lt 64 -or $r[2] -gt 32767 -or $r[3] -gt 32767) { return $null }
    return , $r
}

# window-now.txt's text -> @{ Rect; Full; MonitorId; MonitorRect ([x, y, w, h] or $null); Dpi }, $null when it has no
# valid rect= and full= (hos_coop_state_parse's rule). Pure.
function ConvertFrom-KitLocalWindowNow([string]$Text) {
    $v = @{}
    foreach ($l in @("$Text" -split "\r?\n")) { if ($l -match '^([a-z_]+)=(.*)$') { $v[$Matches[1]] = $Matches[2] } }
    $rect = ConvertFrom-KitLocalRectText $v['rect']
    if (-not $rect -or "$($v['full'])" -notin @('0', '1')) { return $null }
    $dpi = 0
    if ("$($v['dpi'])" -match '^\d+$') { $dpi = [int]$v['dpi'] }
    return @{ Rect = $rect; Full = ($v['full'] -eq '1'); MonitorId = "$($v['monitor_id'])"; MonitorRect = (ConvertFrom-KitLocalRectText $v['monitor_rect']); Dpi = $dpi }
}

# The key of plan slot $Slot of a $Players-game plan with layout $Layout on monitor $Monitor (Get-KitLocalMonitors's):
# players|layout|monitor|slot rect from the monitor's corner|full; monitor = its identity (phase 2: the same monitor
# renumbered by Windows keeps its key), its device name when it has none or with $ByName (the key phase 1 saved). Another
# setup, monitor or share is another key. Pure.
function Get-KitLocalSlotKey([int]$Players, [string]$Layout, $Slot, $Monitor, [switch]$ByName) {
    $mon = if (-not $ByName -and $Monitor -and $Monitor.Id) { "$($Monitor.Id)" -replace '[\t\r\n|]', ' ' } else { "$($Monitor.Name)" }
    $rel = ''
    if ($Slot.Rect -and $Monitor) { $rel = "$($Slot.Rect[0] - $Monitor.Rect[0]),$($Slot.Rect[1] - $Monitor.Rect[1]),$($Slot.Rect[2]),$($Slot.Rect[3])" }
    return "$Players|$Layout|$mon|$rel|$(if ($Slot.Full) { '1' } else { '0' })"
}

# Whether two rects ([x, y, w, h]) are the same place within $Slack pixels each. Pure.
function Test-KitLocalPlaceNear([int[]]$A, [int[]]$B, [int]$Slack = $script:KitLocalPlaceSlack) {
    if (-not $A -or -not $B -or $A.Count -ne 4 -or $B.Count -ne 4) { return $false }
    for ($i = 0; $i -lt 4; $i++) { if ([math]::Abs($A[$i] - $B[$i]) -gt $Slack) { return $false } }
    return $true
}

# A seat's window-places.txt: @( @{ Key; Rect; Full; MonitorRect; Dpi; MonitorId } ), newest first. Lines:
# key <tab> x,y,w,h <tab> full <tab> monitor x,y,w,h <tab> dpi <tab> monitor id. A line not read is left out.
function Read-KitLocalPlaces([string]$Profile) {
    $out = @()
    if (-not $Profile) { return , $out }
    $text = ''
    try { $text = [System.IO.File]::ReadAllText((Get-KitLocalPlaceFile $Profile $script:KitLocalPlacesFile)) } catch { return , $out }
    foreach ($l in @($text -split "\r?\n")) {
        $f = $l -split "\t"
        if ($f.Count -lt 6 -or -not $f[0]) { continue }
        $r = ConvertFrom-KitLocalRectText $f[1]
        if (-not $r -or $f[2] -notin @('0', '1')) { continue }
        $out += , @{ Key = $f[0]; Rect = $r; Full = ($f[2] -eq '1'); MonitorRect = (ConvertFrom-KitLocalRectText $f[3]); Dpi = $(if ($f[4] -match '^\d+$') { [int]$f[4] } else { 0 }); MonitorId = $f[5] }
    }
    return , $out
}

function Save-KitLocalPlaces([string]$Profile, [object[]]$Places) {
    $lines = @(@($Places) | Where-Object { $_ } | Select-Object -First $script:KitLocalPlacesMax | ForEach-Object {
        "$($_.Key)`t$($_.Rect -join ',')`t$(if ($_.Full) { '1' } else { '0' })`t$(if ($_.MonitorRect) { $_.MonitorRect -join ',' })`t$($_.Dpi)`t$("$($_.MonitorId)" -replace '[\t\r\n]', ' ')"
    })
    $f = Get-KitLocalPlaceFile $Profile $script:KitLocalPlacesFile
    try {
        if (-not $lines.Count) { if (Test-Path -LiteralPath $f) { Remove-Item -LiteralPath $f -Force }; return }
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $f) | Out-Null
        [System.IO.File]::WriteAllText($f, (($lines -join "`r`n") + "`r`n"))
    } catch { }
}

# What a seat's window-now.txt ($Now, ConvertFrom-KitLocalWindowNow's) does to its places ($Places) for the slot it was
# started in ($Seat: run-shape.txt's slot=, slot_rect=, slot_full=): its slot's entry replaced by the window's state, or
# taken out when the window is at the slot's own place (same full; for a window, within $script:KitLocalPlaceSlack).
# Returns the new list (newest first). No slot recorded or no state: the list as it is. Pure.
function Merge-KitLocalPlace([object[]]$Places, $Now, $Seat) {
    $Places = @(@($Places) | Where-Object { $_ })
    $key = if ($Seat) { "$($Seat['slot'])" } else { '' }
    if (-not $Now -or -not $key) { return , $Places }
    $slotFull = "$($Seat['slot_full'])" -eq '1'
    $slotRect = ConvertFrom-KitLocalRectText "$($Seat['slot_rect'])"
    # (full screen in both: the same place only on the slot's monitor; F11 out, drag to another monitor, F11 in is a
    # place of its own. A monitor or slot rect not known: the same, as before)
    $onSlotMonitor = $true
    $mr = $Now.MonitorRect
    if ($slotFull -and $slotRect -and $mr) {
        $cx = $slotRect[0] + [int]($slotRect[2] / 2); $cy = $slotRect[1] + [int]($slotRect[3] / 2)
        $onSlotMonitor = $cx -ge $mr[0] -and $cx -lt ($mr[0] + $mr[2]) -and $cy -ge $mr[1] -and $cy -lt ($mr[1] + $mr[3])
    }
    $same = ($Now.Full -eq $slotFull) -and ($(if ($slotFull) { $onSlotMonitor } else { Test-KitLocalPlaceNear $Now.Rect $slotRect }))
    # (a full-screen slot whose window is not full screen but still at the slot's own place: the game's full screen was
    # not taken (Set-KitLocalFullScreen's "fills the monitor as a window"), or the game closed or crashed before it was:
    # the launcher's place, not the player's. Remembered, it turned the slot into a framed window at every later start,
    # and the moves of that window then won over local_monitors (rc-0144-4, 12-20))
    if (-not $same -and $slotFull -and -not $Now.Full -and $slotRect -and (Test-KitLocalPlaceNear $Now.Rect $slotRect)) { $same = $true }
    $rest = @($Places | Where-Object { $_.Key -ne $key })
    if ($same) { return , $rest }
    return , @(@(@{ Key = $key; Rect = $Now.Rect; Full = $Now.Full; MonitorRect = $Now.MonitorRect; Dpi = $Now.Dpi; MonitorId = $Now.MonitorId }) + $rest)
}

# A seat's window-now.txt folded into its window-places.txt (Merge-KitLocalPlace) and removed: the next game of the seat
# starts where the launcher says (patch-v4 0049 reads a file that is there over HOS_COOP_WINDOW_RECT). $Forget (the
# player's Place the windows): the file is removed unread.
function Update-KitLocalPlaces([string]$Profile, [switch]$Forget) {
    if (-not $Profile) { return }
    $f = Get-KitLocalPlaceFile $Profile $script:KitLocalPlaceNowFile
    $text = $null
    try { if (-not $Forget) { $text = [System.IO.File]::ReadAllText($f) } } catch { }
    try { if (Test-Path -LiteralPath $f) { Remove-Item -LiteralPath $f -Force } } catch { }
    if ($null -eq $text) { return }
    $now = ConvertFrom-KitLocalWindowNow $text
    $seat = Read-KitLocalSeatFile $Profile
    if (-not $now -or -not $seat -or -not $seat['slot']) { return }
    Save-KitLocalPlaces $Profile (Merge-KitLocalPlace (Read-KitLocalPlaces $Profile) $now $seat)
}

# Where a remembered place ($Entry, Read-KitLocalPlaces's) goes on $Monitors now: @{ Monitor; Rect; By ('id' or 'place');
# Why = '' } or @{ Why = <why it is not used> }. Its monitor: the one with its monitor_id (phase 2; one monitor only):
# moved = the place moves with it, another size = not used; else the one whose rect is its monitor_rect (phase 1's rule,
# also when the game's id and the launcher's differ). At least $script:KitLocalPlaceOnScreen pixels of it each way must be
# on that monitor's work area. Pure.
function Resolve-KitLocalOwnPlace($Entry, [object[]]$Monitors) {
    $mr = $Entry.MonitorRect
    $m = $null; $by = ''
    $r = @($Entry.Rect)
    $id = ConvertTo-KitLocalMonitorId "$($Entry.MonitorId)"
    if ($id) {
        $hits = @(@($Monitors) | Where-Object { $_.Id -and (ConvertTo-KitLocalMonitorId $_.Id) -ieq $id })
        if ($hits.Count -eq 1) {
            $m = $hits[0]; $by = 'id'
            if ($mr) {
                if (($m.Rect[2] - $m.Rect[0]) -ne $mr[2] -or ($m.Rect[3] - $m.Rect[1]) -ne $mr[3]) { return @{ Why = 'its monitor changed size' } }
                $dx = $m.Rect[0] - $mr[0]; $dy = $m.Rect[1] - $mr[1]
                $r = @(($r[0] + $dx), ($r[1] + $dy), $r[2], $r[3])
            }
        }
    }
    if (-not $m -and $mr) {
        $m = @(@($Monitors) | Where-Object { $_.Rect[0] -eq $mr[0] -and $_.Rect[1] -eq $mr[1] -and ($_.Rect[2] - $_.Rect[0]) -eq $mr[2] -and ($_.Rect[3] - $_.Rect[1]) -eq $mr[3] })[0]
        if ($m) { $by = 'place' }
    }
    if (-not $m) { return @{ Why = 'its monitor is not connected (or changed size or place)' } }
    $w = $m.Work
    $iw = [math]::Min($r[0] + $r[2], $w[2]) - [math]::Max($r[0], $w[0])
    $ih = [math]::Min($r[1] + $r[3], $w[3]) - [math]::Max($r[1], $w[1])
    if ($iw -lt $script:KitLocalPlaceOnScreen -or $ih -lt $script:KitLocalPlaceOnScreen) { return @{ Why = 'it is not on the screen' } }
    return @{ Monitor = $m; Rect = $r; By = $by; Why = '' }
}

# The one insertion point (Get-KitLocalLayout): each slot of $Layout gets its key (Key; SlotRect and SlotFull: the plan's
# own, for run-shape.txt), and the seat of $Profiles (player i = $Profiles[i - 1]; '' none) its remembered place for that
# key: its rect, full screen, monitor, DPI, frame and picture size replace the slot's (Own = $true). $Forget: each seat's
# window-now.txt is removed unread and the entry of its slot now taken out (Place the windows: the setup's places).
# Lines for the plan go in $Layout.OwnNotes (a place not used, and why).
function Set-KitLocalOwnPlaces([hashtable]$Layout, [string[]]$Profiles, [switch]$Forget) {
    $plan = $Layout.Plan
    $slots = @($plan.Slots)
    $Layout.OwnNotes = @(); $Layout.OwnLog = @()
    for ($i = 0; $i -lt $slots.Count; $i++) {
        $s = $slots[$i]
        if (-not $s) { continue }
        $m = @(@($Layout.Monitors) | Where-Object { $_.Index -eq $s.Monitor })[0]
        $s.Key = Get-KitLocalSlotKey $slots.Count $plan.Layout $s $m
        $s.SlotRect = $s.Rect; $s.SlotFull = [bool]$s.Full
        $prof = if ($Profiles -and $Profiles.Count -gt $i) { "$($Profiles[$i])" } else { '' }
        if (-not $prof) { continue }
        Update-KitLocalPlaces $prof -Forget:$Forget
        $places = Read-KitLocalPlaces $prof
        $e = @($places | Where-Object { $_.Key -eq $s.Key })[0]
        if (-not $e -and $m -and $m.Id) {
            # (an entry phase 1 keyed by the monitor's device name: taken over under the identity key, once)
            $old = Get-KitLocalSlotKey $slots.Count $plan.Layout $s $m -ByName
            $e = @($places | Where-Object { $_.Key -eq $old })[0]
            if ($e) {
                $e.Key = $s.Key
                $places = @(@($e) + @($places | Where-Object { $_.Key -ne $old -and $_.Key -ne $s.Key }))
                Save-KitLocalPlaces $prof $places
            }
        }
        if (-not $e) { continue }
        # (an entry an older kit kept for a full-screen slot: a window at the slot's own place (Merge-KitLocalPlace's rule
        # now) is no place of the player's: forgotten, the slot full screen again)
        $stale = $s.Full -and -not $e.Full -and $s.Rect -and (Test-KitLocalPlaceNear $e.Rect @($s.Rect))
        if ($Forget -or $stale) { Save-KitLocalPlaces $prof @($places | Where-Object { $_.Key -ne $s.Key }); continue }
        $use = Resolve-KitLocalOwnPlace $e $Layout.Monitors
        if ($use.Why) { $Layout.OwnNotes += "player $($i + 1)'s own window place is not used: $($use.Why)."; continue }
        if ($s.Named -and $use.Monitor.Index -ne $s.Monitor) {
            # (the setup names this player's monitor (local_monitors): a place left on another monitor (a move, or a
            # window that ended up there) does not move the player off it; forgotten, said once)
            $Layout.OwnNotes += "player $($i + 1)'s own window place is not used: it is on another monitor than the setup's (local_monitors)."
            Save-KitLocalPlaces $prof @($places | Where-Object { $_.Key -ne $s.Key }); continue
        }
        # (log only, design N3: the game's monitor_id and the launcher's id for one monitor should be the same string)
        if ($use.By -eq 'place' -and "$($e.MonitorId)" -and "$($use.Monitor.Id)") { $Layout.OwnLog += "  Log: player $($i + 1)'s own place found by its monitor's place, not its id (game: $($e.MonitorId); launcher: $($use.Monitor.Id))." }
        $um = $use.Monitor
        $dpi = $um.Dpi; $frame = Get-KitLocalFrame $dpi
        $scr = @($um.Rect[0], $um.Rect[1], ($um.Rect[2] - $um.Rect[0]), ($um.Rect[3] - $um.Rect[1]))
        $Layout.Rects[$i] = $use.Rect; $Layout.Dpis[$i] = $dpi; $Layout.Frames[$i] = $frame; $Layout.Full[$i] = [bool]$e.Full
        $Layout.Clients[$i] = if ($plan.Fit -eq '16:9') { @(0, 0) } elseif ($e.Full) { @($scr[2], $scr[3]) } else { Get-KitLocalClient $use.Rect $frame }
        if ($i -eq 0) { $Layout.Dpi = $dpi; $Layout.Frame = $frame }
        $s.Rect = $use.Rect; $s.Full = [bool]$e.Full; $s.Screen = $scr; $s.Monitor = $um.Index; $s.Name = $um.Name; $s.Dpi = $dpi; $s.Own = $true
    }
}

# Says the plan (console: when a layout key is set or there is a Note or Problem) and logs it (logs\local-coop.log, always).
function Write-KitLocalPlan([string]$Kit, [hashtable]$Layout) {
    $plan = $Layout.Plan
    $lines = @("Local co-op layout: $($plan.Layout)$(if ($plan.Fit -ne 'fill') { ", picture $($plan.Fit)" }), $(@($Layout.Monitors).Count) monitor(s)")
    foreach ($s in $plan.Slots) {
        $m = @($Layout.Monitors | Where-Object { $_.Index -eq $s.Monitor })[0]
        $where = if (-not $s.Rect) { 'free (where the game opens it)' } elseif ($s.Full) { 'full screen' } else { "at $($s.Rect[0]),$($s.Rect[1]) $($s.Rect[2])x$($s.Rect[3])" }
        if ($s.Own) { $where = "your own place, $where" }
        $lines += "  player $($s.Player): $(Get-KitLocalMonitorLabel $m), $where"
    }
    foreach ($n in $plan.Notes) { $lines += "  Note: $n" }
    foreach ($p in $plan.Problems) { $lines += "  Problem: $p" }
    foreach ($n in @($Layout.OwnNotes)) { if ($n) { $lines += "  Note: $n" } }
    $own = @(@($plan.Slots) | Where-Object { $_ -and $_.Own }).Count -gt 0
    if ($plan.Layout -ne 'tile' -or $plan.Notes -or $plan.Problems -or $own -or @($Layout.OwnNotes).Count) {
        foreach ($l in $lines) { Write-Host $l -ForegroundColor $(if ($l -like '  Problem:*') { 'Yellow' } else { 'Gray' }) }
    }
    # (log only: each monitor's identity, the one window-now.txt's monitor_id is matched with)
    $log = @($lines) + @(@($Layout.Monitors) | Where-Object { $_ -and $_.Id } | ForEach-Object { "  monitor $($_.Index) id: $($_.Id)" }) + @(@($Layout.OwnLog) | Where-Object { $_ })
    Write-KitLocalLog $Kit $log
}

# The switches for player $Player's window in $Layout, with the player's own output_res from $Folder's options file.
# A full-screen slot: the picture is the monitor's shape; the window opens at its monitor's work area's size.
function Get-KitLocalPlayerShape([hashtable]$Layout, [int]$Player, [string]$Folder) {
    if (-not $Layout -or $Player -lt 1 -or $Player -gt $Layout.Clients.Count) { return @{} }
    $dpi = if ($Layout.Dpis) { $Layout.Dpis[$Player - 1] } else { $Layout.Dpi }
    $s = Get-KitLocalShapeEnv $Layout.Clients[$Player - 1] $dpi (Get-KitLocalOutputSize $Folder)
    # (patch-v4 0032: the window's place, x,y,w,h in physical pixels as Set-KitLocalWindowPlace puts it; an environment
    # switch, so after Longshot's own restart the game comes back there, display.c)
    $r = if ($Layout.Rects -and $Layout.Rects.Count -ge $Player) { @($Layout.Rects[$Player - 1]) } else { @() }
    if ($r.Count -eq 4) { $s['HOS_COOP_WINDOW_RECT'] = ($r | ForEach-Object { [int]$_ }) -join ',' }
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

# A game that runs already goes where the plan says too (the Local co-op page's Start and Place the windows). What its
# window needs: 'keep' (a free layout; full screen with no saved layout ($Saved, Test-KitLocalSaved), as before the
# rows; or full screen already on its full-screen slot's monitor), 'leave' (full screen
# where the plan wants a window or another monitor: back to a window, then placed) or 'place'.
function Get-KitLocalWindowMove([bool]$Free, [bool]$IsFull, [bool]$SlotFull, [bool]$OnSlotMonitor, [bool]$Saved = $true) {
    if ($Free) { return 'keep' }
    if (-not $IsFull) { return 'place' }
    if (-not $Saved) { return 'keep' }
    if ($SlotFull -and $OnSlotMonitor) { return 'keep' }
    return 'leave'
}

function Get-KitLocalWindowOf([int]$ProcessId) { return [KitLocalWin32]::MainWindow([uint32]$ProcessId) }

# Row 1507 (a game 1 that "did not take the close"): .NET's Process.CloseMainWindow asks only the first visible,
# unowned window of the process in z-order, and says no (posts nothing) when there is none or that one is disabled; it
# never looks further, and a box of the game's own (MessageBoxA(NULL): Longshot's AV1 or graphics card warning) in front
# of the game window takes the close instead of the game. So the close goes to the game's own window, by its class
# (Longshot host/display.c "Longshot", or "Hookshot": the module's rule, coop_window_brand.cpp IsGameWindowClass),
# as its close button does: WM_CLOSE, which the game's window takes even disabled (display.c wndproc: the game exits).
# A process with no such window (another kind of game) gets CloseMainWindow as before.
# $Windows: the process's top-level windows, KitLocalWin32.WindowsOf lines ("handle|class|visible|owned|disabled").
# The window to close, or $null. Pure.
function Select-KitLocalCloseWindow([string[]]$Windows) {
    $all = @(@($Windows) | Where-Object { $_ } | ForEach-Object {
        $f = "$_".Split('|')
        if ($f.Count -ge 5) { [pscustomobject]@{ Handle = [long]$f[0]; Class = $f[1]; Visible = $f[2] -eq '1'; Owned = $f[3] -eq '1'; Disabled = $f[4] -eq '1' } }
    })
    $game = @($all | Where-Object { $_.Class -ceq 'Longshot' -or $_.Class -ceq 'Hookshot' })
    $pick = @($game | Where-Object { $_.Visible }) + $game
    if ($pick.Count) { return $pick[0] }
    return $null
}

# Asks game $Process to close as its window's close button does (Select-KitLocalCloseWindow). Returns @{ Asked = $true
# when asked; Why = '' or which case it was when not: no window of its process, the game window refused the post (Windows'
# error), or .NET's main window none or disabled }. $List (tests): the process id -> its WindowsOf lines; $Post (tests):
# a window -> 0 posted or Windows' error.
function Request-KitLocalGameClose($Process, [scriptblock]$List = $null, [scriptblock]$Post = $null) {
    $id = 0; try { $id = [int]$Process.Id } catch { }
    $lines = @()
    try { $lines = @(if ($List) { & $List $id } else { Initialize-KitLocalWin32; [KitLocalWin32]::WindowsOf([uint32]$id) }) } catch { }
    $w = Select-KitLocalCloseWindow $lines
    if ($w) {
        $err = -1
        try { $err = if ($Post) { [int](& $Post $w) } else { [KitLocalWin32]::Close([IntPtr]$w.Handle) } } catch { }
        if ($err -eq 0) { return @{ Asked = $true; Why = '' } }
        return @{ Asked = $false; Why = "its window ($($w.Class)$(if (-not $w.Visible) { ', hidden' })$(if ($w.Disabled) { ', disabled' })) refused the close (Windows error $err)" }
    }
    $main = $false
    try { $Process.Refresh() } catch { }
    try { $main = [bool]$Process.CloseMainWindow() } catch { }
    if ($main) { return @{ Asked = $true; Why = '' } }
    if (-not $lines.Count) { return @{ Asked = $false; Why = "no window of its process $id was found" } }
    return @{ Asked = $false; Why = "none of its $($lines.Count) windows is the game's (visible: $(@($lines | Where-Object { "$_".Split('|')[2] -eq '1' }).Count))" }
}

# @{ Full = in the game's full screen now; Monitor = [left, top, right, bottom] of the window's monitor }.
function Get-KitLocalWindowState([IntPtr]$Handle) {
    return @{ Full = ([KitLocalWin32]::FillsScreen($Handle) -and [KitLocalWin32]::FullScreenShown($Handle)); Monitor = [KitLocalWin32]::MonitorOf($Handle) }
}

# Out of the game's full screen; $true once it is a window again (within $Seconds).
function Exit-KitLocalFullScreen([IntPtr]$Handle, [int]$Seconds = 5) {
    if (-not [KitLocalWin32]::FullScreen($Handle, $false)) { return $false }
    $until = (Get-Date).AddSeconds($Seconds)
    do {
        Start-Sleep -Milliseconds 250
        $full = (Get-KitLocalWindowState $Handle).Full
    } while ($full -and (Get-Date) -lt $until)
    return (-not $full)
}

# The running game $ProcessId of player $Player to its slot of $Layout (nothing when it shows no window).
function Set-KitLocalRunningWindow([int]$ProcessId, [int]$Player, [hashtable]$Layout) {
    if ($Player -lt 1 -or $Player -gt $Layout.Rects.Count) { return }
    $h = Get-KitLocalWindowOf $ProcessId
    if ($h -eq [IntPtr]::Zero) { return }
    $rect = $Layout.Rects[$Player - 1]
    $slot = $Layout.Plan.Slots[$Player - 1]
    $now = Get-KitLocalWindowState $h
    $m = $now.Monitor; $w = $slot.Screen
    $on = [bool]($m -and $w -and $m[0] -eq $w[0] -and $m[1] -eq $w[1] -and ($m[2] - $m[0]) -eq $w[2] -and ($m[3] - $m[1]) -eq $w[3])
    $move = Get-KitLocalWindowMove (-not $rect) $now.Full ([bool]$slot.Full) $on (Test-KitLocalSaved $Layout.Kit)
    if ($move -eq 'keep') { return }
    # (R2: a window already in its part as a window is not moved again: Place and the module's move-only order repeat)
    if ($move -eq 'place' -and -not $slot.Full -and $rect -and (Test-KitLocalRectIs ([KitLocalWin32]::Rect($h)) $rect) -and [KitLocalWin32]::Rect($h)) { return }
    if ($move -eq 'leave' -and -not (Exit-KitLocalFullScreen $h)) {
        Write-Host "  window $Player stays full screen (the game did not leave it): F11 in that game, then place the windows again." -ForegroundColor Yellow
        return
    }
    Set-KitLocalSlotWindow $h $rect $Player $Layout
}

# The game's own full screen for a window already on its monitor (its Insert menu's Fullscreen row, WM_APP + 7: it fills
# the window's monitor, display.c fullscreen_target). Confirmed within $Seconds: whole monitor and the game's full screen
# shown (FullScreenShown: no caption or the framed property). Not taken:
# the window stays filling the work area. Full screen on another monitor (R1: the player's saved Fullscreen monitor
# wins over the window's): back to a window, placed again. Returns "window N full screen on monitor M: yes/no ...".
function Set-KitLocalFullScreen([IntPtr]$Handle, $Slot, [int[]]$Rect, [int]$Player, [int]$Seconds = 5) {
    $head = "window $Player full screen on monitor $($Slot.Monitor)"
    if (-not [KitLocalWin32]::FullScreen($Handle, $true)) { return "$($head): no (the request was not sent). It fills the monitor as a window; F11 in that game for full screen." }
    $until = (Get-Date).AddSeconds($Seconds); $fills = $false
    do {
        Start-Sleep -Milliseconds 250
        $fills = [KitLocalWin32]::FillsScreen($Handle) -and [KitLocalWin32]::FullScreenShown($Handle)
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

# fix-local-games-memory-share-0143 (rca-devlost-local-two-games-0143): Windows gives each game of a local session nearly
# the whole card, and each Longshot game sizes itself by its own allowance and the whole card (Longshot 4.1.0
# vk_main.cpp:890-904, texture_budget.h, vram_pressure.h), so two games hold about twice the card: the driver pages, the
# queue stalls and the adapter is reset (both games 'device lost'). Every game of a local session therefore starts with
# RX_VK_TEST_VRAM_MB = its share of the card (Longshot's own switch: vk_memory.cpp test_vram_bytes bounds the card's size
# everywhere the renderer sizes by it, the driver's allowance included; Longshot 3.2's vk_memory.cpp reads it too).
# The player's own RX_VK_TEST_VRAM_MB (the environment this script was started with, or the longshot_env.txt the game
# reads) is kept as it is. One game (Solo, online, split screen): nothing set.
$script:KitLocalVramAtLoad = $env:RX_VK_TEST_VRAM_MB
# (fix-local-games-vram-over-allowance-0144: game 1's Start the games runs this script in game 1's environment, which holds
# the share its own start set: OOT_COOP_VRAM_SHARE names it, so it is not taken for the player's own value)
if ($script:KitLocalVramAtLoad -and $script:KitLocalVramAtLoad -eq $env:OOT_COOP_VRAM_SHARE) { $script:KitLocalVramAtLoad = $null }
$script:KitLocalVramFloorMB = 4096   # (Longshot's own floor: 4 GB of video memory, its docs/user/requirements.md:30)
# REFUSE vs WARN under the floor (an open owner point of the RCA): $true = no game is started; $false = a yellow line and
# the games start with their share. Test-KitLocalVramRefused is the one place that reads it.
$script:KitLocalVramRefuse = $true
# The hookshot/PIN-v4 commit whose gpu/vk/vk_memory.cpp test_vram_bytes was checked to read RX_VK_TEST_VRAM_MB (local_coop_test
# goes red on a bump until it is checked again: the switch is a diag one, gpu/vk/switches.def:820; v4.3.0 and v4.3.1: vk_memory.cpp:6183, its
# callers vk_main.cpp:1178, :2627 and vk_vma.cpp:45, :1232, the same ones as v4.2.0's and v4.1.0's).
$script:KitLocalVramPin = 'd5018a967f6b31bc1f1663e3f2c43ec5efc2a961'

# The card the games share: the largest adapter of Get-KitGpuMemory with 1 GB or more, $null when none (integrated only,
# unreadable).
function Get-KitLocalCard {
    return (@(Get-KitGpuMemory | Where-Object { [double]$_.GB -ge 1 } | Sort-Object { [double]$_.GB } -Descending) | Select-Object -First 1)
}

# Each game's share of the card in MB: floor(card MB / games); 0 for one game or no card of 1 GB or more.
function Get-KitLocalVramShare([int]$Games) {
    if ($Games -lt 2) { return 0 }
    $c = Get-KitLocalCard
    if (-not $c) { return 0 }
    return [int][math]::Floor([double]$c.GB * 1024 / $Games)
}

function Test-KitLocalVramRefused([int]$Share) {
    return ($Share -gt 0 -and $Share -lt $script:KitLocalVramFloorMB -and $script:KitLocalVramRefuse)
}

# What the launcher says about video memory before game 2 opens: @{ Share; Refuse; Line } ('' when no card was found).
function Get-KitLocalVramVerdict([int]$Games) {
    $share = Get-KitLocalVramShare $Games
    $c = Get-KitLocalCard
    $line = ''
    if ($share -gt 0 -and $share -lt $script:KitLocalVramFloorMB) {
        $line = "Local co-op: $Games games need about 4 GB of video memory each; this PC's $($c.Name) has $($c.GB) GB. Play with fewer players on this PC, or online with a second PC."
    } elseif ($share -gt 0) {
        $line = "Local co-op: each of the $Games games gets $share MB of video memory ($($c.Name), $($c.GB) GB)."
    }
    return @{ Share = $share; Refuse = (Test-KitLocalVramRefused $share); Line = $line }
}

# The files of switches a game of the session reads, in the order the game takes the first one there is: HOS_ENV_FILE's,
# else the profile's longshot_env.txt (Longshot 4), else the game folder's config\longshot_env.txt or its own
# (Longshot 4 build-core game_env.rs file_of; Longshot 3.2 hos_main.c load_longshot_env: beside the game).
function Get-KitLocalEnvFiles([string]$ProfileDir, [string]$GameDir) {
    if ($env:HOS_ENV_FILE) { return @($env:HOS_ENV_FILE) }
    $f = @()
    if ($ProfileDir) { $f += (Join-Path $ProfileDir 'longshot_env.txt') }
    if ($GameDir) { $f += @((Join-Path $GameDir 'config\longshot_env.txt'), (Join-Path $GameDir 'longshot_env.txt')) }
    return $f
}

# True when the player set RX_VK_TEST_VRAM_MB: in the environment this script started with, or in the first file of
# $Files that is there (a line RX_VK_TEST_VRAM_MB=<value>, not a note).
function Test-KitLocalVramOwn([string[]]$Files) {
    if ($script:KitLocalVramAtLoad) { return $true }
    foreach ($f in @($Files | Where-Object { $_ })) {
        if (-not (Test-Path -LiteralPath $f -PathType Leaf)) { continue }
        $t = ''
        try { $t = [System.IO.File]::ReadAllText($f) } catch { }
        return ($t -match '(?m)^[\uFEFF\s]*RX_VK_TEST_VRAM_MB[ \t]*=[ \t]*[^\s#]')
    }
    return $false
}

function Write-KitLocalVramLine($Verdict) {
    if (-not $Verdict.Line) { return }
    if ($Verdict.Share -lt $script:KitLocalVramFloorMB) { Write-Host $Verdict.Line -ForegroundColor Yellow } else { Write-Host $Verdict.Line }
}

# Writes $Lines to the kit's logs\local-coop.log (the console lines of a local start that the zip must have).
# Rows 557/562: the launcher's word while it works, for game 1's page (it shows the line, and its wait counts silence
# from the last word, besides watching this launcher's process): "working=<line>" alone in $Result, which the answer
# (started= ...) replaces at the end. A module before this reads only started=, so to it the file is still unwritten
# (it waits its old 60 s); this module with an older kit hears no word and waits on the launcher's process instead.
function Write-KitLocalWorking([string]$Result, [string]$Text) {
    if ($Result) { try { [System.IO.File]::WriteAllText($Result, "working=$Text`r`n" + (Get-KitLocalPad1Line)) } catch { } }
}

# fix-local-pad-assign-0151: player 1's controller as this start claimed it (Lock-KitLocalPads: 0 keyboard, N the PC's
# pad number, -1 nothing claimed) for a game 1 that already runs (Add-KitLocalCoopV4, Add-KitLocalCoop): its module set
# itself to "controller 1" when it asked for the start (coop_pause.cpp LocalAct), but this PC's number 1 can be the pad
# the setup window gave player 2, and both games then read it (player report 0.15.0: one controller drove both games,
# the other nothing). "pad1=none" or "pad1=N" in the result file, its working lines too (the module applies it while it
# waits: CoopLocalStart::ParsePlayer1Pad); '' with nothing claimed. Pure.
function ConvertTo-KitLocalPad1([int]$Number) {
    if ($Number -eq 0) { return 'none' }
    if ($Number -ge 1 -and $Number -le 8) { return "$Number" }
    return ''
}
function Get-KitLocalPad1Line {
    if ($script:KitLocalPad1) { return "pad1=$($script:KitLocalPad1)`r`n" }
    return ''
}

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
function Set-KitLocalEnvironment([int]$Player, [int]$Port, [string]$Password, [int]$Fps, [hashtable]$Shape = @{}, [string]$ProfileDir = '',
        [int]$VramMB = 0, [string]$GameDir = '') {
    foreach ($k in $script:KitLocalRunKeys) {
        Remove-Item -Path "env:$k" -ErrorAction SilentlyContinue
    }
    # (fix-local-games-memory-share-0143: $VramMB, the game's share of the card (Get-KitLocalVramShare); the player's own
    # value, in the environment or the game's longshot_env.txt, is kept as it is)
    # (fix-local-games-vram-over-allowance-0144: on Longshot 4 the same share goes in the game's vram-share.txt, which it reads
    # again in play (kit-paths.ps1 Start-KitV4Play); OOT_COOP_VRAM_SHARE says the value is the kit's, for a launcher the game starts)
    $script:KitV4VramShareMB = 0
    if ($script:KitLocalVramAtLoad) { $env:RX_VK_TEST_VRAM_MB = $script:KitLocalVramAtLoad }
    elseif ($VramMB -gt 0 -and -not (Test-KitLocalVramOwn (Get-KitLocalEnvFiles $ProfileDir $GameDir))) {
        $env:RX_VK_TEST_VRAM_MB = "$VramMB"
        $env:OOT_COOP_VRAM_SHARE = "$VramMB"
        $script:KitV4VramShareMB = $VramMB
    }
    # (v4 local co-op only, patch-v4 0049: the game writes its window's own state there; window memory, Update-KitLocalPlaces)
    if ($ProfileDir) {
        $now = Get-KitLocalPlaceFile $ProfileDir $script:KitLocalPlaceNowFile
        try { New-Item -ItemType Directory -Force -Path (Split-Path -Parent $now) | Out-Null } catch { }
        $env:HOS_COOP_WINDOW_STATE = $now
    }
    foreach ($k in $Shape.Keys) {   # (OutputSet is no variable: LONGSHOT_SET's entry, below)
        if ($k -ne 'OutputSet') { [Environment]::SetEnvironmentVariable($k, "$($Shape[$k])") }
    }
    Set-KitSessionLists   # (v4: the title waits, 0028; the player's own Field of view, row 325 undone)
    # (v4, patch-v4 0029: the window's output size for the run; with HOS_ASPECT the game takes its narrow shape)
    if ($Shape['OutputSet']) { $env:LONGSHOT_SET = Add-KitEnvEntry $env:LONGSHOT_SET "$($Shape['OutputSet'])" }
    if ($Player -eq 1) {
        $env:OOT_COOP_LOCAL_HOST = "${Port}:$Password"
        $p1 = if ($script:KitLocalPadNumbers) { [int]@($script:KitLocalPadNumbers)[0] } else { -1 }   # (Lock-KitLocalPads: 0 keyboard)
        $env:LICHII_COOP_PAD = if ($p1 -eq 0) { 'none' } elseif ($p1 -gt 0) { "$p1" } else { '1' }
        $env:LICHII_COOP_KEYBOARD = 'focus'
        $env:HOS_FULLSCREEN = '0'                 # (this run only: the player's own options file stays as it is)
        if ($Fps -gt 0) { $env:HOS_FPS_MAX = "$Fps" }   # (local_fps only: else the player's own cap)
        if ($script:KitLocalPlayer1Color) { $env:LICHII_COOP_COLOR = $script:KitLocalPlayer1Color }
        if ($script:KitLocalVoiceAtLoad) { $env:LICHII_COOP_VOICE = $script:KitLocalVoiceAtLoad }
    } else {
        $env:HOS_WINDOW_NOACTIVATE = '1'          # (opens behind: the focus stays where it is)
        $env:LICHII_COOP_VOICE = 'off'            # (this run only: game 1 has the voice; the kit's file stays as it is)
        if ($script:KitLocalMusic -ne 'all') {    # (local_music = all: every game plays it, as before 0.15.0)
            $env:LICHII_COOP_MUSIC = 'off'        # (this run only: game 1 plays the music, every game its sound effects;
        }                                         #  patch-v4 0064, design-local-coop-music-0144)
    }
}

# Notes the games of this session for collect-logs.cmd: <game>\local-players\instances.txt ("<player>=<folder>"); game 1's
# module reads its highest player as the session's games (coop_pause.cpp Init, CoopLocalStart::GamesListed). Longshot 4:
# $Game is the module home (<version>\squadala, the module's game folder: patch-v4 0027) and each folder a profile.
function Write-KitLocalInstances([string]$Game, [string[]]$Folders) {
    New-Item -ItemType Directory -Force -Path (Join-Path $Game 'local-players') | Out-Null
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

# ---- Longshot 4 local co-op (design-longshot4-install section 3, phase I1b) ----
# One game folder, one PROFILE per player: player 1 the Squadala profile, 2-4 profileB-D (Get-KitV4ProfileDir), each
# played by the same Longshot.exe with play --profile (each profile has its own lock, v4 build.md:392-406). All games
# start at once: the v3 wait past the prompts (shared cache\prompts\ of the instance folders, design-crash-0433) has
# no v4 counterpart, and each game's lines go to its own profile's run log (Start-KitV4Play). Player N's coop.ini,
# coop-player.ini, coop-kit.txt and player-key.txt are in <profile>\squadala\ (the bridge reads that coop.ini first,
# appendix A3 (5)). Game N's window, camera and cap are run settings (play --set: never written, its own saved
# choices stay; profiles.md:228-236); the kit never writes settings.toml. They are LONGSHOT_KEEP too (Start-KitV4Play,
# patch-v4 0032): they outlive Longshot's own restart, are never saved, and a change the player makes in the game wins.
# $Full: the plan puts this game full screen on its own monitor (Set-KitLocalFullScreen): Borderless (fullscreen_mode
# choice 1, graphics mod.toml:50-64) so a click on another monitor never minimises it. It still starts windowed; after
# Longshot's own restart it starts full screen by itself (keep: entries, LONGSHOT_KEEP alone) on the monitor its window
# is made on (fullscreen_monitor 0 = Auto, the window's monitor; HOS_COOP_WINDOW_RECT, Get-KitLocalPlayerShape).
function Get-KitV4LocalSet([int]$Player, [int]$Fps, [switch]$Full) {
    $s = @('system/graphics:fullscreen=0')   # (a toggle; graphics mod.toml:27, switch HOS_FULLSCREEN)
    if ($Full) { $s += @('system/graphics:fullscreen_mode=1', 'keep:system/graphics:fullscreen=1', 'keep:system/graphics:fullscreen_monitor=0') }
    if ($Player -gt 1) {
        $s += 'system/controls:mouse_camera=2'   # (2 = Off: v4 docs/dev/reference/input.md:384)
        # (the cap's INI numbers: -1 = 30, 0 = 60; graphics mod.toml:271-283. Player 1's cap: HOS_FPS_MAX, Set-KitLocalEnvironment)
        if ($Fps -gt 0) { $s += "system/graphics:frame_rate_cap=$(if ($Fps -eq 30) { '-1' } else { '0' })" }
    }
    return $s
}

# ---- Player N's mods (fix-v4-local-pack): a real copy of player 1's mods\ in player N's profile ----
# Longshot 4 never follows a link (api disk.rs: a junction or symlink is EntryKind::Other), so player N's game reads
# only folders that really are in <profileN>\mods. Longshot's own `mod add <folder>` cannot put them there: it reads the
# whole folder into memory, at most MOD_MAX = 512 MiB (modtool sources.rs read_folder; the co-op pack is ~712 MB), and
# writes it to mods\<owner~name> (service.rs add_file/folder_name), not to the mods\coop-puppet player 1's list names.
# So every mod of player 1's (each folder and .lsmod in mods\ but _* ones, which Longshot skips: the pack being made,
# mods\_coop-puppet.new) is mirrored at the same name: hard links to player 1's files (same disk: no space, no time),
# else copies (one line, after a free-space check). Player 1's files are never written in place by the start (the pack
# is swapped in by a rename, puppet-pack.ps1), so a remade pack shows as a changed listing and is mirrored again.
# A folder whose listing (name, size, time of each file) is player 1's is left as it is; a mod player 1 no longer has
# goes; files at the top of mods\ (the module's own coop-mods.settings.json) are player N's own and stay, but for the
# settings the host decides (Sync-KitV4LocalSharedSettings: player 1's at every start).
$script:KitLocalLinkFiles = $true   # (tests: $false = no hard links, copies)
$script:KitLocalFreeBytes = -1      # (tests: the free space of player N's disk; -1 = ask the disk)

function Get-KitLocalModSign([string]$Path) {
    $i = Get-Item -LiteralPath $Path -Force -ErrorAction SilentlyContinue
    if (-not $i) { return '' }
    if (-not $i.PSIsContainer) { return "|$($i.Length)|$($i.LastWriteTimeUtc.Ticks)" }
    $root = $i.FullName.TrimEnd('\') + '\'
    [string[]]$rows = @(foreach ($f in $i.EnumerateFiles('*', [System.IO.SearchOption]::AllDirectories)) { "$($f.FullName.Substring($root.Length))|$($f.Length)|$($f.LastWriteTimeUtc.Ticks)" })
    [Array]::Sort($rows, [StringComparer]::OrdinalIgnoreCase)
    return ($rows -join "`n")
}

# Removes a file or folder; a link (junction) is removed alone, never what it points to (.NET's recursive delete removes
# a reparse point without entering it).
function Remove-KitLocalModItem([string]$Path) {
    $i = Get-Item -LiteralPath $Path -Force -ErrorAction SilentlyContinue
    if (-not $i) { return }
    if (-not $i.PSIsContainer) { [System.IO.File]::Delete($i.FullName) }
    elseif ($i.Attributes -band [System.IO.FileAttributes]::ReparsePoint) { [System.IO.Directory]::Delete($i.FullName, $false) }
    else { [System.IO.Directory]::Delete($i.FullName, $true) }
}

function New-KitLocalFileLink([string]$Link, [string]$Target) {
    if (-not $script:KitLocalLinkFiles) { return $false }
    if (-not ('KitLocal.HardLink' -as [type])) {
        try {
            Add-Type -Namespace KitLocal -Name HardLink -MemberDefinition '[DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] public static extern bool CreateHardLink(string lpFileName, string lpExistingFileName, IntPtr lpSecurityAttributes);'
        } catch { $script:KitLocalLinkFiles = $false; return $false }
    }
    return [KitLocal.HardLink]::CreateHardLink($Link, $Target, [IntPtr]::Zero)
}

# $From (a mod folder or .lsmod of player 1's) into $To (not there yet): hard links, else copies. { Ok; Copied (bytes); Why }.
function Copy-KitLocalModTree([string]$From, [string]$To, [int]$Player, [string]$Label) {
    $src = Get-Item -LiteralPath $From -Force
    $base = $src.FullName.TrimEnd('\').Length + 1
    $files = @(if ($src.PSIsContainer) { $src.EnumerateFiles('*', [System.IO.SearchOption]::AllDirectories) } else { $src })
    $dests = @(foreach ($f in $files) { if ($src.PSIsContainer) { Join-Path $To $f.FullName.Substring($base) } else { $To } })
    if ($src.PSIsContainer) {
        New-Item -ItemType Directory -Force -Path $To | Out-Null
        foreach ($d in $src.EnumerateDirectories('*', [System.IO.SearchOption]::AllDirectories)) { New-Item -ItemType Directory -Force -Path (Join-Path $To $d.FullName.Substring($base)) | Out-Null }
    }
    # (one link tried first: a disk without hard links, or another disk, copies them all)
    $link = $files.Count -gt 0 -and (New-KitLocalFileLink $dests[0] $files[0].FullName)
    $copied = [long]0
    if (-not $link) {
        $need = [long]0; foreach ($f in $files) { $need += $f.Length }
        $free = [long]$script:KitLocalFreeBytes
        if ($free -lt 0) { try { $free = [System.IO.DriveInfo]::new([System.IO.Path]::GetPathRoot($To)).AvailableFreeSpace } catch { $free = [long]::MaxValue } }
        $mb = [math]::Ceiling($need / 1MB)
        if ($need + 64MB -gt $free) { return [pscustomobject]@{ Ok = $false; Copied = 0; Why = "no room to copy it: $mb MB needed, $([math]::Floor($free / 1MB)) MB free" } }
        if ($files.Count) { Write-Host "Local co-op: player ${Player}: copying $Label ($mb MB)..." }
    }
    try {
        for ($k = $(if ($link) { 1 } else { 0 }); $k -lt $files.Count; $k++) {
            if ($link -and (New-KitLocalFileLink $dests[$k] $files[$k].FullName)) { continue }
            [System.IO.File]::Copy($files[$k].FullName, $dests[$k], $true)
            $copied += $files[$k].Length
        }
    } catch { return [pscustomobject]@{ Ok = $false; Copied = $copied; Why = $_.Exception.Message } }
    return [pscustomobject]@{ Ok = $true; Copied = $copied; Why = '' }
}

# Player N's mods\ made player 1's (see above). Returns the names it put in again (changed or new).
function Sync-KitV4LocalMods([string]$Main, [string]$Dir, [int]$Player) {
    $src = Join-Path $Main 'mods'
    $dst = Join-Path $Dir 'mods'
    $done = @()
    if (-not (Test-Path -LiteralPath $src -PathType Container)) { return $done }
    New-Item -ItemType Directory -Force -Path $dst | Out-Null
    $want = @{}
    foreach ($i in @(Get-ChildItem -LiteralPath $src -Force)) {
        if ($i.Name.StartsWith('_')) { continue }
        if ($i.PSIsContainer -or $i.Extension -ieq '.lsmod') { $want[$i.Name] = $i }
    }
    foreach ($i in @(Get-ChildItem -LiteralPath $dst -Force)) {
        if (-not ($i.PSIsContainer -or $i.Extension -ieq '.lsmod') -or $want.ContainsKey($i.Name)) { continue }
        if ($i.Name.StartsWith('_') -and -not $i.Name.StartsWith('_squadala-sync-')) { continue }
        Remove-KitLocalModItem $i.FullName
    }
    foreach ($name in @($want.Keys | Sort-Object)) {
        $from = $want[$name].FullName
        $to = Join-Path $dst $name
        if ((Test-Path -LiteralPath $to) -and ((Get-KitLocalModSign $from) -ceq (Get-KitLocalModSign $to))) { continue }
        $label = if ($name -eq 'coop-puppet') { 'the co-op pack' } else { $name }
        $tmp = Join-Path $dst "_squadala-sync-$name"
        Remove-KitLocalModItem $tmp
        $r = Copy-KitLocalModTree $from $tmp $Player $label
        if (-not $r.Ok) {
            Remove-KitLocalModItem $tmp
            Remove-KitLocalModItem $to
            Write-Host "Local co-op: player ${Player}: $label is not in game $Player ($($r.Why)); game $Player starts without it." -ForegroundColor Yellow
            continue
        }
        Remove-KitLocalModItem $to
        Move-Item -LiteralPath $tmp -Destination $to
        $done += $name
    }
    return $done
}

# fix-local-coop-join-wait-0144 (Wolf, 0.14.2: game 2 made a seed nobody played for a minute before its join went out):
# coop-mods.settings.json at the top of mods\ is player N's own (Sync-KitV4LocalMods leaves it), but its SHARED settings
# (each mod's mod.json: "shared": true, the randomizer's on/seed/preset/settings) are the host's in co-op, and player 1
# hosts every local session. Player N kept an older session's seed there while profile.json (player 1's, above) had
# player 1's on, so at its start game 2's randomizer planned its own seed again (coop_rando Plan: "is made again for
# the other mods' size tables", ~1 min) and switched rows the host's values then took back. At every start player N's
# shared values become player 1's (a value player 1 has not set: player N's goes too, so both have the mod's default);
# its other settings stay its own. Player 1's file not readable: left as it is (the welcome's host values still win).
# Returns how many values changed.
function ConvertTo-KitLocalSettingsTable($Object) {
    $t = [ordered]@{}
    if ($Object -is [System.Management.Automation.PSCustomObject]) {
        foreach ($p in $Object.PSObject.Properties) {
            $one = [ordered]@{}
            if ($p.Value -is [System.Management.Automation.PSCustomObject]) {
                foreach ($q in $p.Value.PSObject.Properties) { if ($q.Value -is [string]) { $one[$q.Name] = $q.Value } }
            }
            $t[$p.Name] = $one
        }
    }
    return $t
}

function Sync-KitV4LocalSharedSettings([string]$Main, [string]$Dir, [int]$Player) {
    $m1 = Join-Path $Main 'mods'
    $mN = Join-Path $Dir 'mods'
    if (-not (Test-Path -LiteralPath $mN -PathType Container)) { return 0 }
    $shared = @{}
    foreach ($d in @(Get-ChildItem -LiteralPath $m1 -Directory -Force -ErrorAction SilentlyContinue)) {
        if ($d.Name.StartsWith('_')) { continue }
        $mj = Join-Path $d.FullName 'mod.json'
        if (-not (Test-Path -LiteralPath $mj -PathType Leaf)) { continue }
        try { $man = [System.IO.File]::ReadAllText($mj) | ConvertFrom-Json } catch { continue }
        if (-not $man -or -not ($man.id -is [string]) -or -not $man.id) { continue }
        $keys = @(foreach ($s in @($man.settings)) { if ($s -and $s.shared -eq $true -and $s.key -is [string]) { $s.key } })
        if ($keys.Count) { $shared[$man.id] = $keys }
    }
    if (-not $shared.Count) { return 0 }
    $f1 = Join-Path $m1 'coop-mods.settings.json'
    $fN = Join-Path $mN 'coop-mods.settings.json'
    $one = [ordered]@{}
    if (Test-Path -LiteralPath $f1 -PathType Leaf) {
        try { $j1 = [System.IO.File]::ReadAllText($f1) | ConvertFrom-Json } catch { return 0 }
        if (-not $j1 -or -not ($j1.settings -is [System.Management.Automation.PSCustomObject])) { return 0 }
        $one = ConvertTo-KitLocalSettingsTable $j1.settings
    }
    $all = [ordered]@{}
    if (Test-Path -LiteralPath $fN -PathType Leaf) {
        try { $jN = [System.IO.File]::ReadAllText($fN) | ConvertFrom-Json } catch { $jN = $null }
        if ($jN -and $jN.settings -is [System.Management.Automation.PSCustomObject]) { $all = ConvertTo-KitLocalSettingsTable $jN.settings }
    }
    $changed = 0
    foreach ($id in @($shared.Keys | Sort-Object)) {
        $from = if ($one.Contains($id)) { $one[$id] } else { [ordered]@{} }
        if (-not $all.Contains($id)) { $all[$id] = [ordered]@{} }
        $to = $all[$id]
        foreach ($k in $shared[$id]) {
            if ($from.Contains($k)) {
                if (-not $to.Contains($k) -or $to[$k] -cne $from[$k]) { $to[$k] = $from[$k]; $changed++ }
            } elseif ($to.Contains($k)) {
                $to.Remove($k); $changed++
            }
        }
        if (-not $to.Count) { $all.Remove($id) }
    }
    if (-not $changed) { return 0 }
    $text = (ConvertTo-Json -InputObject ([ordered]@{ settings = $all }) -Depth 4) + "`n"
    [System.IO.File]::WriteAllText("$fN.new", $text, (New-Object System.Text.UTF8Encoding($false)))
    Move-Item -LiteralPath "$fN.new" -Destination $fN -Force
    Write-Host "Local co-op: player ${Player}: $changed of the host's mod settings (the randomizer's seed among them) taken from player 1's."
    return $changed
}

# Player N's profile: profile.json written at every start from player 1's (the same game and upscalers, so the same
# game folder; the same mods list, whose paths Sync-KitV4LocalMods makes true in player N's mods\; its own name),
# trust.json as player 1's (what player 1 accepted for those mods), settings\ copied once from player 1's, its own saves.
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
    $trust = Join-Path $main 'trust.json'
    if (Test-Path -LiteralPath $trust -PathType Leaf) { Copy-Item -LiteralPath $trust -Destination (Join-Path $dir 'trust.json') -Force }
    elseif (Test-Path -LiteralPath (Join-Path $dir 'trust.json')) { Remove-Item -LiteralPath (Join-Path $dir 'trust.json') -Force }
    # (No junction any more: Longshot 4 never follows a link (api disk.rs: a link is EntryKind::Other), so a mods\
    # junction is "no mods" to the game. One an older kit made is removed: our module's ModsRoot follows it and would
    # list player 1's mods. Only the link goes; Directory.Delete with recursive off never touches the folder it points to.)
    $mods = Join-Path $dir 'mods'
    # (Test-Path first: a first start has no mods\ yet, and Get-Item's error was a TerminatingError line in the start's
    # transcript, logs\local-coop-start.log, though caught: Wolf's "Cannot find path ...\profileB\mods")
    if (Test-Path -LiteralPath $mods) {
        try {
            $it = Get-Item -LiteralPath $mods -Force -ErrorAction Stop
            if ($it.LinkType -eq 'Junction') { [System.IO.Directory]::Delete($mods, $false) }
        } catch { }
    }
    # (then player 1's mods into player N's own mods\: the co-op pack, Character Select, randomizer seeds, the player's own)
    try { [void](Sync-KitV4LocalMods $main $dir $Player) }
    catch { Write-Host "Local co-op: player ${Player}: player 1's mods were not copied ($($_.Exception.Message)); game $Player starts without them." -ForegroundColor Yellow }
    try { [void](Sync-KitV4LocalSharedSettings $main $dir $Player) }
    catch { Write-Host "Local co-op: player ${Player}: the host's mod settings were not taken from player 1's ($($_.Exception.Message)); game $Player keeps its own until it joins." -ForegroundColor Yellow }
    return $dir
}

# The whole v4 start: $Players games. Returns the game processes (longshot-game.exe, game 1 first).
# Row 508 on Longshot 4: whether game 1 (the host, $Game, started at $Since) is up for the others to join: its window
# placed in player 1's part of $Place once it shows (Set-KitLocalWindows, up to $Seconds), then still running $Settle s
# after its start (Get-KitLocalClosed: a game that dies at its start does so within seconds). $false when it exited.
# Every v4 path waits here before it starts game 2 and up (the start and a restarted game 1), as v3 waits for game 1
# with Wait-KitLocalPastPrompts: a game 1 that closed leaves no host, so no other game is started.
function Wait-KitV4LocalHost($Game, [datetime]$Since, [hashtable]$Place, [int]$Seconds = 120, [int]$Settle = 10) {
    if (-not $Game) { return $false }
    if (@((Set-KitLocalWindows @($Game) $Seconds $Place @(1)).Closed).Count) { return $false }
    return (@(Get-KitLocalClosed @($Game) $Since $Settle @(1)).Count -eq 0)
}

function Start-KitLocalCoopV4([string]$Kit, $Install, [int]$Players, [int]$PlaceSeconds = 120, [int]$Settle = 10) {
    $l1 = Get-KitV4Layout $Install (Get-KitV4ProfileDir $Install 1) -Fresh
    if (@(Get-KitV4RunningGames $l1.GameDir).Count) {
        Write-Host 'Local co-op: games of an earlier session still run. Close them first, then start again, or press Place the windows in game 1.' -ForegroundColor Yellow
        return @()
    }
    # (fix-local-games-memory-share-0143: each game's share of the card, said before any game opens; under Longshot's floor
    # no game is started, Test-KitLocalVramRefused)
    $vram = Get-KitLocalVramVerdict $Players
    Write-KitLocalVramLine $vram
    if ($vram.Refuse) { Write-KitLocalLog $Kit @($vram.Line); return @() }
    $port = Get-KitLocalPort
    $password = New-KitLocalPassword
    $fps = Get-KitLocalFps $Kit
    $script:KitLocalMusic = Get-KitLocalMusic $Kit   # (local_music: which games play the music, Set-KitLocalEnvironment)
    $script:KitLocalPlayer1Color = "$env:LICHII_COOP_COLOR"   # (with the setup window's colour for player 1: Save-KitLocalSetup)
    Set-KitLocalPlayer1Name $l1.CoopIni
    $layouts = @($l1)
    $script:KitLocalPadDir = Get-KitLocalV4PadDir $l1   # (the SDL3 the builder reads the pads with: local-pads.ps1)
    $script:KitLocalPadNumbers = @(Lock-KitLocalPads $Kit $Players)
    for ($p = 2; $p -le $Players; $p++) {
        $lp = Get-KitV4Layout $Install (Initialize-KitV4LocalProfile $Install $p) -Fresh
        Write-KitLocalPlayer $lp.ProfileCoopDir $Kit $p $port $password $fps -V4 -Pad $script:KitLocalPadNumbers[$p - 1]
        if ($lp.GameDir -ne $l1.GameDir) { Write-Host "Local co-op: player $p's profile plays another game folder ($($lp.GameDir)); it may build first." -ForegroundColor Yellow }
        $layouts += $lp
    }
    # (game 1's module counts the session's games from it: Start missing games and the page's count)
    try { Write-KitLocalInstances $l1.ModuleHome @($layouts | Select-Object -Skip 1 | ForEach-Object { $_.Profile }) } catch { Write-Host "Local co-op: instances.txt not written: $($_.Exception.Message)" }
    Write-Host "Local co-op: $Players games on this PC. Game 1 (keyboard and controller 1) hosts; games 2-$Players (controllers 2-$Players) join it."
    Write-Host '  In each game, load your save or press Continue as usual. Closing game 1 ends the session.'
    Write-Host "Local co-op: $(Get-KitLocalGpuText) for $Players games."   # (row 508 B2: in start-log.txt)
    $saved = @{}
    foreach ($k in $script:KitLocalRunKeys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k) }
    $place = Get-KitLocalLayout $Players -Kit $Kit -Profiles @($layouts | ForEach-Object { $_.Profile })
    $builders = @()
    $g1 = $null; $hostLost = $false
    $began = Get-Date
    try {
        for ($p = 1; $p -le $Players; $p++) {
            $shape = Get-KitLocalPlayerShape $place $p $layouts[$p - 1].GameDir
            Set-KitLocalEnvironment $p $port $password $fps $shape -ProfileDir $layouts[$p - 1].Profile -VramMB $vram.Share -GameDir $layouts[$p - 1].GameDir
            $b = $null
            try { $b = Start-KitV4Play $layouts[$p - 1] (Get-KitV4LocalSet $p $fps -Full:($place.Full[$p - 1])) } catch { Write-Host "Local co-op: game $p did not start: $($_.Exception.Message)" -ForegroundColor Red }
            # (R2: what this seat's builder was started with, for Place the windows' refit: Add-KitLocalCoopV4)
            if ($b) { [void](Save-KitLocalSeatShape $layouts[$p - 1].Profile $b $shape (Get-KitLocalSlotFull $place $p) $script:KitV4LastKeepBase (Get-KitLocalPlanSlot $place $p)) }
            $builders += , $b
            if ($p -gt 1) { continue }
            # (row 508: game 1 first: it hosts. The others start once its window shows and it still runs (Wait-KitV4LocalHost),
            # as Start-KitLocalCoop waits for it on v3; a game 1 that closed or never came up starts none of them)
            $g1 = if ($b) { Get-KitV4GameProcess $b 120 } else { $null }
            if ($g1 -and $Players -gt 1) { Write-Host "Local co-op: game 1 started; waiting for its window before games 2-$Players ..." }
            if (-not (Wait-KitV4LocalHost $g1 $began $place $PlaceSeconds $Settle)) { $hostLost = $true; break }
        }
    } finally {
        foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
    }
    if ($hostLost) {
        $lines = @("Local co-op: game 1 did not start. Its run log: $($l1.RunLog). Run collect-logs.cmd and send the zip.")
        if ($g1) {
            $lines = @(Get-KitLocalClosedLine 1 $g1 $l1.GameExe $began $l1.RunLog -Layout v4)
        }
        $lines += 'Local co-op: no other game was started (they would join game 1, which closed).'
        foreach ($l in $lines) { Write-Host $l -ForegroundColor Red }
        Write-KitLocalLog $Kit $lines
        $script:KitLocalClosed = @(1)
        Unlock-KitLocalPads $Kit 0   # (game 1 lost: the launcher lets go of its numbers now)
        return @()
    }
    # (each game with its player: a game that did not come up leaves no gap that shifts the later windows)
    $games = @($g1); $who = @(1); $none = @()
    for ($i = 1; $i -lt $Players; $i++) {
        $g = if ($builders[$i]) { Get-KitV4GameProcess $builders[$i] 120 } else { $null }
        if ($g) { $games += $g; $who += ($i + 1) } else { $none += ($i + 1) }
    }
    foreach ($p in $none) {
        $l = "Local co-op: game $p did not start. Its run log: $($layouts[$p - 1].RunLog). Run collect-logs.cmd and send the zip."
        Write-Host $l -ForegroundColor Red
        Write-KitLocalLog $Kit @($l)
    }
    # (game 1's window is placed already: Wait-KitV4LocalHost. A game 1 that closed since is said as a closed game)
    $rest = @(); $restWho = @()
    for ($i = 1; $i -lt $games.Count; $i++) { $rest += $games[$i]; $restWho += $who[$i] }
    $placing = Set-KitLocalWindows $rest $PlaceSeconds $place $restWho
    Unlock-KitLocalPads $Kit
    $gone1 = $false
    try { $gone1 = [bool]$g1.HasExited } catch { }
    # (an array from the start: `1 + @(...)` is a number plus an array and throws, so game 1 is added to an empty array)
    $closedNow = @()
    if ($gone1) { $closedNow += 1 }
    $closedNow = @($closedNow + @($placing.Closed) | Where-Object { $_ })
    Write-Host "Local co-op: $($placing.Placed + [int](-not $gone1)) of $Players windows placed."
    foreach ($p in $closedNow) {
        $lines = @(Get-KitLocalClosedLine $p $games[[array]::IndexOf($who, $p)] $layouts[$p - 1].GameExe $began $layouts[$p - 1].RunLog -Layout v4)
        foreach ($l in $lines) { Write-Host $l -ForegroundColor Red }
        Write-KitLocalLog $Kit $lines
    }
    $script:KitLocalClosed = @($closedNow + $none | Sort-Object -Unique)
    return $games
}

# The player (2 to 9) of a game whose exe is $Path when it is <game>\local-players\playerN\...; 0 for any other path.
# ($Root is <game>\local-players\ with its last \. In a .NET pattern the folder's \ is \\: one \ at its end does not parse.)
function Get-KitLocalPlayerOfPath([string]$Root, [string]$Path) {
    if (-not $Root -or -not $Path -or -not $Path.StartsWith($Root, [StringComparison]::OrdinalIgnoreCase)) { return 0 }
    if ($Path.Substring($Root.Length) -match '^(?i)player([2-9])\\') { return [int]$Matches[1] }
    return 0
}

# The players 2..N whose game runs now (a longshot.exe started from <game>\local-players\playerN): player -> process id.
function Get-KitLocalRunningIds([string]$Game) {
    $root = (Join-Path $Game 'local-players').TrimEnd('\') + '\'
    $out = @{}
    foreach ($p in @(Get-Process longshot -ErrorAction SilentlyContinue)) {
        $n = Get-KitLocalPlayerOfPath $root "$($p.Path)"
        if ($n) { $out[$n] = $p.Id }
    }
    return $out
}
function Get-KitLocalRunning([string]$Game) { return @((Get-KitLocalRunningIds $Game).Keys | Sort-Object) }

# (Longshot 4)
# Player -> the process id of the game its builder runs, for the players of $Running (Get-KitV4LocalRunning's).
function Get-KitV4LocalRunningIds($Install, [int[]]$Running) {
    $out = @{}
    if (-not $Running) { return $out }
    $builders = @(Get-CimInstance Win32_Process -Filter "Name = 'Longshot.exe'" -ErrorAction SilentlyContinue)
    foreach ($p in $Running) {
        $b = @($builders | Where-Object { @(Get-KitV4LocalRunning $Install 4 @("$($_.CommandLine)")) -contains $p })
        if (-not $b) { continue }
        $g = Get-KitV4GameProcess @{ Id = $b[0].ProcessId; HasExited = $false } 0
        if ($g) { $out[$p] = $g.Id }
    }
    return $out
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
        [int]$CloseSeconds = 20, [scriptblock]$Launch = $null, [scriptblock]$Close = $null, [int]$VramMB = 0) {
    $old = $null
    try { $old = Get-Process -Id $HostPid -ErrorAction Stop } catch { return @{ State = 'kept'; Game = $null; Why = "Game 1 (process $HostPid) was not found, so it was not restarted." } }
    if (-not (Test-KitProcessIs $old $Exe)) {
        return @{ State = 'kept'; Game = $null; Why = 'Game 1 was not restarted (another program has its process number).' }
    }
    # (row 1507: the game's own window, not .NET's first window of the process: Request-KitLocalGameClose)
    $ask = @{ Asked = $false; Why = 'the close said no' }
    if ($Close) { try { $ask.Asked = [bool](& $Close $old) } catch { } } else { $ask = Request-KitLocalGameClose $old }
    if (-not $ask.Asked) { return @{ State = 'kept'; Game = $null; Why = "This game did not take the close ($($ask.Why)), so it keeps its picture (bars in its part)." } }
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
        Set-KitLocalEnvironment 1 $Port $Password $Fps (Get-KitLocalPlayerShape $Layout 1 $dir) -VramMB $VramMB -GameDir $dir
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
# Start-KitV4Play as Start-KitLocalCoopV4 starts them. -Restart (row 446): game 1 is restarted first with its part's
# shape (Restart-KitLocalHostV4), as Add-KitLocalCoop does on v3.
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
# Whether another process holds profile $Profile's lock now: the builder that plays it holds <profile>\.longshot.lock
# with a whole-file lock (build-core lock.rs ProfileLock::take, try_lock) until it ends. Only reads, as
# ProfileLock::held: a profile with no lock file is not held.
function Test-KitV4ProfileHeld([string]$Profile) {
    if (-not $Profile) { return $false }
    $f = Join-Path $Profile '.longshot.lock'
    if (-not (Test-Path -LiteralPath $f)) { return $false }
    $s = $null
    try {
        $s = [System.IO.File]::Open($f, 'Open', 'Read', 'ReadWrite')
        try { $s.Lock(0, [long]::MaxValue); $s.Unlock(0, [long]::MaxValue); return $false } catch [System.IO.IOException] { return $true }
    } catch { return $false } finally { if ($s) { $s.Dispose() } }
}

# ---- Row R2 (design-local-seat-reshape): a running game refit to a layout chosen after the games run ----
# A game reads its picture's shape once, at its start (HOS_ASPECT, output_res, HOS_WINDOW_SIZE, full screen), and its
# builder (Longshot.exe) keeps the start's environment (HOS_COOP_WINDOW_RECT, LONGSHOT_KEEP/_BASE) for Longshot's own
# restart. So each start of a seat records what its builder was started with in <profile>\squadala\run-shape.txt
# (Save-KitLocalSeatShape), valid only for that builder (pid + its StartTime); Place the windows compares it with the
# seat's shape in the new layout (Test-KitLocalReshape): same shape = moved, another shape = restarted, only after a
# second press that confirms the seats the first press named (Add-KitLocalCoopV4 -Reshape).
# The settings that decide the picture among the run's keep entries (Get-KitV4LocalSet): a player who saved another value
# of one in the game chose their own picture ('own'). Any other keep entry (frame cap, mouse camera, Field of view) never does.
$script:KitLocalShapeKeys = @('system/graphics:fullscreen', 'system/graphics:fullscreen_mode', 'system/graphics:fullscreen_monitor')
$script:KitLocalSeatFile = 'run-shape.txt'

# Whether player $Player's part of $Place is full screen: its plan slot's own Full (a value per player), else the layout's list.
function Get-KitLocalSlotFull($Place, [int]$Player) {
    if (-not $Place -or $Player -lt 1) { return $false }
    if ($Place.Plan -and $Place.Plan.Slots -and @($Place.Plan.Slots).Count -ge $Player) { return [bool]@($Place.Plan.Slots)[$Player - 1].Full }
    if ($Place.Full -and @($Place.Full).Count -ge $Player) { return [bool]@($Place.Full)[$Player - 1] }
    return $false
}

# The shape a seat is compared by, from Get-KitLocalPlayerShape's switches: @{ aspect; output_res; window_size; full; rect }.
function ConvertTo-KitLocalSeatShape([hashtable]$Shape, [bool]$Full) {
    if (-not $Shape) { $Shape = @{} }
    return @{ aspect = "$($Shape['HOS_ASPECT'])"; output_res = "$($Shape['HOS_OUTPUT_RES'])"; window_size = "$($Shape['HOS_WINDOW_SIZE'])"
        full = $(if ($Full) { '1' } else { '0' }); rect = "$($Shape['HOS_COOP_WINDOW_RECT'])" }
}

function Get-KitLocalSeatPath([string]$Profile) { return (Join-Path (Join-Path $Profile 'squadala') $script:KitLocalSeatFile) }

# run-shape.txt as key -> value; $null when there is none or it cannot be read.
function Read-KitLocalSeatFile([string]$Profile) {
    if (-not $Profile) { return $null }
    $text = $null
    try { $text = [System.IO.File]::ReadAllText((Get-KitLocalSeatPath $Profile)) } catch { return $null }
    $out = @{}
    foreach ($l in @($text -split "\r?\n")) { if ($l -match '^([a-z_]+)=(.*)$') { $out[$Matches[1]] = $Matches[2] } }
    return $out
}

# Written at every start of a seat (Start-KitLocalCoopV4, Add-KitLocalCoopV4's started and restarted seats): its builder
# ($Builder: Id, StartTime), the shape it was started with ($Shape: Get-KitLocalPlayerShape's switches; $Full), placed= its
# rect (Set-KitLocalWindows puts it there) and the LONGSHOT_KEEP_BASE that start set ($KeepBase, Start-KitV4Play's).
# $true when written. No builder (its start failed): nothing.
function Save-KitLocalSeatShape([string]$Profile, $Builder, [hashtable]$Shape, [bool]$Full, [string]$KeepBase, $Slot = $null) {
    $id = 0; $start = 0
    try { $id = [int]$Builder.Id } catch { }
    try { if ($Builder.StartTime) { $start = ([datetime]$Builder.StartTime).ToUniversalTime().Ticks } } catch { }
    if (-not $Profile -or $id -le 0) { return $false }
    $s = ConvertTo-KitLocalSeatShape $Shape $Full
    $lines = @("builder=$id", "builder_start=$start", "aspect=$($s.aspect)", "output_res=$($s.output_res)", "window_size=$($s.window_size)",
        "full=$($s.full)", "rect=$($s.rect)", "placed=$($s.rect)", "keep_base=$KeepBase") + @(ConvertTo-KitLocalSeatSlot $Slot)
    try {
        $f = Get-KitLocalSeatPath $Profile
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $f) | Out-Null
        [System.IO.File]::WriteAllText($f, (($lines -join "`r`n") + "`r`n"))
        return $true
    } catch { return $false }
}

# Window memory: the plan slot a seat runs in ($Slot, a Get-KitLocalLayout plan slot with Key, SlotRect, SlotFull), as
# run-shape.txt's slot=, slot_rect=, slot_full= lines (none without a key): what its window-now.txt is folded under.
function ConvertTo-KitLocalSeatSlot($Slot) {
    if (-not $Slot -or -not $Slot.Key) { return @() }
    $r = if ($Slot.SlotRect -and @($Slot.SlotRect).Count -eq 4) { (@($Slot.SlotRect) | ForEach-Object { [int]$_ }) -join ',' } else { '' }
    return @("slot=$($Slot.Key)", "slot_rect=$r", "slot_full=$(if ($Slot.SlotFull) { '1' } else { '0' })")
}

# Plan slot $Player of $Place (Get-KitLocalLayout's), $null when there is none.
function Get-KitLocalPlanSlot($Place, [int]$Player) {
    if (-not $Place -or -not $Place.Plan -or $Player -lt 1 -or @($Place.Plan.Slots).Count -lt $Player) { return $null }
    return @($Place.Plan.Slots)[$Player - 1]
}

# placed= rewritten after a move (the rest of the file as it is), and the slot it now runs in ($Slot: window memory's
# slot lines, ConvertTo-KitLocalSeatSlot); nothing when the seat has no file.
function Set-KitLocalSeatPlaced([string]$Profile, $Rect, $Slot = $null) {
    $f = Read-KitLocalSeatFile $Profile
    if (-not $f) { return }
    $r = if ($Rect -and @($Rect).Count -eq 4) { (@($Rect) | ForEach-Object { [int]$_ }) -join ',' } else { '' }
    $slotLines = @(ConvertTo-KitLocalSeatSlot $Slot)
    try {
        $p = Get-KitLocalSeatPath $Profile
        $lines = @([System.IO.File]::ReadAllText($p) -split "\r?\n" | Where-Object { $_ } | ForEach-Object { if ($_ -like 'placed=*') { "placed=$r" } else { $_ } })
        if ($slotLines.Count) { $lines = @($lines | Where-Object { $_ -notmatch '^slot(_rect|_full)?=' }) + $slotLines }
        [System.IO.File]::WriteAllText($p, (($lines -join "`r`n") + "`r`n"))
    } catch { }
}

# The builder (parent Longshot.exe) of game process $GamePid: @{ Id; Start = its StartTime, UTC ticks }; $null when not found.
function Get-KitLocalBuilderOf([int]$GamePid) {
    try {
        $pp = [int](Get-CimInstance Win32_Process -Filter "ProcessId = $GamePid" -ErrorAction Stop).ParentProcessId
        $b = Get-Process -Id $pp -ErrorAction Stop
        return @{ Id = $pp; Start = $b.StartTime.ToUniversalTime().Ticks }
    } catch { return $null }
}

# Whether the player saved, in the game, another value of a picture setting (KitLocalShapeKeys) than the one its
# profile's settings.toml had when the kit started it ($KeepBase, Get-KitV4KeepBase's text: target=value, a comma as \,).
function Test-KitLocalSeatOwn([string]$Profile, [string]$KeepBase) {
    $settings = Join-Path $Profile 'settings\settings.toml'
    foreach ($e in @([regex]::Split("$KeepBase", '(?<!\\),') | ForEach-Object { $_.Trim() } | Where-Object { $_ })) {
        $target = ($e -split '=', 2)[0].Trim()
        if ($script:KitLocalShapeKeys -notcontains $target) { continue }
        if ((Get-KitV4KeepBase @("$target=") $settings) -ne $e) { return $true }
    }
    return $false
}

# What the kit knows of the running game $GamePid of profile $Profile: @{ State = 'known' | 'unknown' | 'own'; Shape
# (ConvertTo-KitLocalSeatShape's keys); Rect; Placed }. 'known' only when the game's parent is run-shape.txt's builder,
# started at its builder_start (a reused pid is not it; after Longshot's own restart the game is new, its builder is not).
# 'own': known, and the player chose another picture in the game (Test-KitLocalSeatOwn). No file, another builder: 'unknown'.
function Get-KitLocalSeatShape([string]$Profile, [int]$GamePid) {
    $none = @{ State = 'unknown'; Shape = @{}; Rect = ''; Placed = '' }
    $f = Read-KitLocalSeatFile $Profile
    if (-not $f -or $GamePid -le 0) { return $none }
    $b = Get-KitLocalBuilderOf $GamePid
    if (-not $b -or "$($b.Id)" -ne "$($f['builder'])" -or "$($b.Start)" -ne "$($f['builder_start'])") { return $none }
    $shape = @{ aspect = "$($f['aspect'])"; output_res = "$($f['output_res'])"; window_size = "$($f['window_size'])"; full = "$($f['full'])"; rect = "$($f['rect'])" }
    $state = if (Test-KitLocalSeatOwn $Profile "$($f['keep_base'])") { 'own' } else { 'known' }
    return @{ State = $state; Shape = $shape; Rect = "$($f['rect'])"; Placed = "$($f['placed'])" }
}

# One seat: its recorded start ($Old, Get-KitLocalSeatShape's) against its shape in the new layout ($New,
# ConvertTo-KitLocalSeatShape's): 'restart' (picture shape or full screen differs), 'move' (only its place differs),
# 'same', or 'keep' (not known / its player's own picture: moved, never restarted on its own account). Pure.
function Test-KitLocalReshape($Old, [hashtable]$New) {
    if (-not $Old -or $Old.State -ne 'known') { return 'keep' }
    foreach ($k in 'aspect', 'output_res', 'window_size', 'full') { if ("$($Old.Shape[$k])" -ne "$($New[$k])") { return 'restart' } }
    if ("$($Old.Shape['rect'])" -ne "$($New['rect'])" -or "$($Old.Placed)" -ne "$($New['rect'])") { return 'move' }
    return 'same'
}

# The seats to restart from each seat's verdict ($Verdicts: player -> Test-KitLocalReshape's; seat 1 judged only with a
# host pid) and the running seats 2-4 ($Running). Seat 1 'restart' (not -KeepHost) closes the host: Whole, every running
# seat restarts with it and none is "not refit". Else seats 2-4 alone; seat 1 'restart'/'keep' and 'keep' seats are
# NotRefit. Returns @{ Want; NotRefit; Whole }. Pure.
function Get-KitLocalReshapePlan([hashtable]$Verdicts, [int[]]$Running, [switch]$KeepHost) {
    $seats = @(@($Running) | Where-Object { $_ -ge 2 } | Sort-Object -Unique)
    $v1 = $Verdicts[1]
    if ($v1 -eq 'restart' -and -not $KeepHost) { return @{ Want = @(@(1) + $seats); NotRefit = @(); Whole = $true } }
    $want = @(); $no = @()
    if ($v1 -eq 'restart' -or $v1 -eq 'keep') { $no += 1 }
    foreach ($p in $seats) { if ($Verdicts[$p] -eq 'restart') { $want += $p } elseif ($Verdicts[$p] -eq 'keep') { $no += $p } }
    return @{ Want = $want; NotRefit = $no; Whole = $false }
}

# The seats a -Reshape list names ("1,2,3"): numbers 1-4.
function ConvertFrom-KitLocalSeatList([string]$List) {
    return @(@("$List" -split '[,;\s]+') | Where-Object { $_ -match '^[1-4]$' } | ForEach-Object { [int]$_ } | Sort-Object -Unique)
}

# Game 1 ($HostPid) and each running seat's game ($Ids: player -> game pid) to its part of $Place, placed= rewritten;
# $Skip: players not moved (restarted or lost). Nothing when windows cannot be reached.
function Move-KitLocalRunningSeats($Install, [int]$HostPid, [int[]]$Running, [hashtable]$Ids, [hashtable]$Place, [int[]]$Skip = @()) {
    try {
        Initialize-KitLocalWin32
        if ($HostPid -gt 0 -and $Skip -notcontains 1) {
            Set-KitLocalRunningWindow $HostPid 1 $Place
            Set-KitLocalSeatPlaced (Get-KitV4ProfileDir $Install 1) @($Place.Rects)[0] (Get-KitLocalPlanSlot $Place 1)
        }
        foreach ($p in @($Running)) {
            if (-not $Ids[$p] -or $Skip -contains $p) { continue }
            try { Set-KitLocalRunningWindow $Ids[$p] $p $Place } catch { continue }   # (a game closing as it is moved)
            if (@($Place.Rects).Count -ge $p) { Set-KitLocalSeatPlaced (Get-KitV4ProfileDir $Install $p) @($Place.Rects)[$p - 1] (Get-KitLocalPlanSlot $Place $p) }
        }
    } catch { }
}

# The titled windows builder $Id (Longshot.exe) shows now: @{ Class; Title }. Not a window of its own: a console it shares.
# (winit's helper window counts as visible to Windows but has no title.)
function Get-KitV4BuilderWindows([int]$Id) {
    try {
        Initialize-KitLocalWin32
        foreach ($l in [KitLocalWin32]::WindowsOf([uint32]$Id)) {
            $f = $l.Split('|')
            if ($f[2] -ne '1' -or $f[1] -eq 'ConsoleWindowClass') { continue }
            $t = [KitLocalWin32]::Title([IntPtr][long]$f[0])
            if ($t.Trim()) { [pscustomobject]@{ Class = $f[1]; Title = $t } }
        }
    } catch { }
}

# Window titles for a log line: at most 3 of 60 characters, no path and no user name. Pure.
function ConvertTo-KitLocalTitleText([string[]]$Titles, [string]$UserName = $env:USERNAME) {
    return (@(@($Titles) | Where-Object { $_ } | Select-Object -First 3 | ForEach-Object {
        $t = ($_ -replace '[\x00-\x1f"]', ' ') -replace '(?:[A-Za-z]:[\\/]|\\\\).*$', '<path>'
        if ($UserName) { $t = $t -replace [regex]::Escape($UserName), '<user>' }
        '"' + $t.Substring(0, [math]::Min(60, $t.Length)).Trim() + '"'
    }) -join ', ')
}

# After game $GamePid ended: waits until its builder $Builder ($null: not found) has ended and profile $Profile's lock is
# let go. What the builder does after its game (Longshot v4.2.0 and v4.3.1, longshot-builder play.rs) has no time of its
# own: it may measure its whole cache (build-driver storage.rs prune_if_due, slow on a hard drive) or wait 10 s for the
# game's channel, and then ends by itself; a page of its own (a crash) waits for the player. Which of them the players of
# rows 2504 and 2567 met is not known. So its state decides, not a time. Returns @{ State; Seconds; Holder; Titles; Game }:
#   free    ended, the lock let go: the profile can be played again
#   again   it started a game again by itself (the game had asked Longshot for a restart): Game, no second start
#   window  it shows a window that waits for the player: said at once
#   limit   no such window, still there after $Seconds. The default, 120 s, is a product choice (how long a player is
#           left waiting), not a measured time of the builder's.
# Its progress window (title "Longshot" alone, ui windows.slint: a build before its own restart) waits for nobody; a
# message box (class #32770) always does.
# $Tick: given the seconds waited, every 5 s (not named $Say: the caller's block reads its own $Say through this scope).
function Wait-KitV4BuilderLetGo($Builder, [int]$GamePid, [string]$Profile, [int]$Seconds = 120, [scriptblock]$Tick = $null) {
    $t = [System.Diagnostics.Stopwatch]::StartNew()
    $said = 0
    while ($true) {
        $alive = $false
        if ($Builder) { try { $alive = -not $Builder.HasExited } catch { } }
        $out = @{ State = ''; Seconds = [int][math]::Floor($t.Elapsed.TotalSeconds); Holder = $(if ($alive) { $Builder.Id } else { 0 }); Titles = ''; Game = $null }
        if (-not $alive -and -not (Test-KitV4ProfileHeld $Profile)) { $out.State = 'free'; return $out }
        if ($alive) {
            $new = @(Get-CimInstance Win32_Process -Filter "ParentProcessId = $($Builder.Id) AND Name = 'longshot-game.exe'" -ErrorAction SilentlyContinue |
                Where-Object { $_.ProcessId -ne $GamePid -and (Test-KitV4GameProgram "$($_.ExecutablePath)" "$($_.CommandLine)") })
            if ($new.Count) { try { $out.Game = Get-Process -Id $new[0].ProcessId -ErrorAction Stop; $out.State = 'again'; return $out } catch { } }
            $wins = @(Get-KitV4BuilderWindows $Builder.Id)
            $out.Titles = ConvertTo-KitLocalTitleText @($wins | ForEach-Object { $_.Title })
            if (@($wins | Where-Object { $_.Class -eq '#32770' -or $_.Title.Trim() -cne 'Longshot' }).Count) { $out.State = 'window'; return $out }
        }
        if ($t.Elapsed.TotalSeconds -ge $Seconds) { $out.State = 'limit'; return $out }
        if ($Tick -and $out.Seconds -ge $said + 5) { $said = $out.Seconds; & $Tick $said }
        Start-Sleep -Milliseconds 250
    }
}

# Row 446 on Longshot 4, any seat since R2: game $Player ($GamePid, a longshot-game.exe of its profile, $Layout's GameExe)
# is closed as its window's close button does and played again from its profile as Start-KitLocalCoopV4 starts it: its
# part's shape in $Place (LONGSHOT_SET output_res + HOS_ASPECT, patch-v4 0029), the session's $Port and $Password (game 1:
# OOT_COOP_LOCAL_HOST, controller 1 and the keyboard, its colour; games 2-4: coop.ini written again by Write-KitLocalPlayer
# before the close, $Kit's). The builder that played it (its parent Longshot.exe) holds the profile's lock until it ends,
# so it is waited for too (Wait-KitV4BuilderLetGo, at most $LetGoSeconds; $Say is given a line for the
# page meanwhile). Never a lost game when the close is not
# taken or the game does not end: 'kept'. The new start is recorded (Save-KitLocalSeatShape). Returns
# @{ State = 'restarted' | 'kept' | 'lost'; Game; Why; Since; Again ($true: by Longshot itself, its old environment) }. $Close, $Launch (tests): closing the old game ($true when
# asked); starting the new one (given the player: the game process).
function Restart-KitLocalSeatV4($Layout, [int]$Player, [int]$GamePid, [int]$Port, [string]$Password, [int]$Fps, [hashtable]$Place,
        [int]$CloseSeconds = 20, [scriptblock]$Close = $null, [scriptblock]$Launch = $null, [int]$LetGoSeconds = 120, [string]$Kit = '',
        [int]$VramMB = 0, [scriptblock]$Say = $null) {
    $who = "Game $Player"
    $old = $null
    try { if ($GamePid -le 0) { throw 'none' }; $old = Get-Process -Id $GamePid -ErrorAction Stop } catch { return @{ State = 'kept'; Game = $null; Why = "$who (process $GamePid) was not found, so it was not restarted." } }
    if ($Layout.GameExe -and -not (Test-KitProcessIs $old $Layout.GameExe)) { return @{ State = 'kept'; Game = $null; Why = "$who was not restarted (another program has its process number)." } }
    if ($Player -gt 1 -and $Kit) {
        # (its coop.ini first, while it still runs: one that cannot be written keeps the game as it is)
        try { Write-KitLocalPlayer $Layout.ProfileCoopDir $Kit $Player $Port $Password $Fps -V4 } catch { return @{ State = 'kept'; Game = $null; Why = "$who was not restarted: $($_.Exception.Message)" } }
    }
    try { [void]$old.Handle } catch { }   # (opened while it runs: its exit code can be read after)
    $builder = $null
    try {
        $pp = (Get-CimInstance Win32_Process -Filter "ProcessId = $GamePid" -ErrorAction Stop).ParentProcessId
        $b = Get-Process -Id $pp -ErrorAction Stop
        if ($b.ProcessName -ieq 'Longshot') { $builder = $b }
    } catch { }
    # (row 1507: the game's own window, not .NET's first window of the process: Request-KitLocalGameClose)
    $ask = @{ Asked = $false; Why = 'the close said no' }
    if ($Close) { try { $ask.Asked = [bool](& $Close $old) } catch { } } else { $ask = Request-KitLocalGameClose $old }
    if (-not $ask.Asked) { return @{ State = 'kept'; Game = $null; Why = "This game did not take the close ($($ask.Why)), so it keeps its picture (bars in its part)." } }
    $ended = $false
    try { $ended = $old.WaitForExit($CloseSeconds * 1000) } catch { }
    if (-not $ended) { return @{ State = 'kept'; Game = $null; Why = "This game did not close in $CloseSeconds s, so it keeps its picture (bars in its part)." } }
    # (the builder ends by itself unless it asks the player something: Wait-KitV4BuilderLetGo. A second `play` on a
    # profile still held would only show Longshot's "already running" box, build-core single.rs, so nothing is started then)
    $w = Wait-KitV4BuilderLetGo $builder $GamePid $Layout.Profile $LetGoSeconds { param($n) if ($Say) { & $Say "Game $Player is closing ($n s)..." } }
    if ($w.State -eq 'again') {
        # (Longshot's own restart: it still has the shape its builder was started with, so run-shape.txt stays as it is)
        $since = try { $w.Game.StartTime } catch { Get-Date }
        return @{ State = 'restarted'; Game = $w.Game; Why = "$who was started again by Longshot itself."; Since = $since; Again = $true }
    }
    if ($w.State -ne 'free') {
        $code = try { "$($old.ExitCode)" } catch { '' }
        $facts = "(waited $($w.Seconds) s, game exit code $(if ($code) { $code } else { 'not known' }), $(if ($w.Titles) { "windows: $($w.Titles)" } else { 'no window' }))"
        $what = "builder (Longshot.exe$(if ($w.Holder) { ", process $($w.Holder)" })) still holds its profile, so game $Player was not started again."
        $why = if ($w.State -eq 'window') { "$who's $what Close its window. $facts" } else { "$who is still closing: its $what Try again in a moment. $facts" }
        return @{ State = 'lost'; Game = $null; Why = $why }
    }
    $saved = @{}
    $keys = $script:KitLocalRunKeys + @('HOS_RESTART_OF')
    foreach ($k in $keys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k) }
    if ($Player -eq 1) { $script:KitLocalPlayer1Color = "$($saved['LICHII_COOP_COLOR'])" }   # (the colour the kit gave game 1, kept)
    $g = $null; $why = ''
    try {
        if ($Player -eq 1) { Remove-Item -Path 'env:HOS_RESTART_OF' -ErrorAction SilentlyContinue }   # (game 1 may itself have been a restart of Longshot's)
        $shape = Get-KitLocalPlayerShape $Place $Player $Layout.GameDir
        $full = Get-KitLocalSlotFull $Place $Player
        # (window memory: the old game's close wrote window-now.txt; folded under its old slot and removed, so the new
        # game opens in $Place's part, not over it: patch-v4 0049 reads a file that is there at the window's creation)
        Update-KitLocalPlaces $Layout.Profile
        Set-KitLocalEnvironment $Player $Port $Password $Fps $shape -ProfileDir $Layout.Profile -VramMB $VramMB -GameDir $Layout.GameDir
        $since = Get-Date
        for ($try = 1; $try -le 2 -and -not $g; $try++) {   # (one more try: the profile's lock may still be let go)
            try {
                $g = if ($Launch) { & $Launch $Player } else {
                    $bp = Start-KitV4Play $Layout (Get-KitV4LocalSet $Player $Fps -Full:$full)
                    if ($bp) { [void](Save-KitLocalSeatShape $Layout.Profile $bp $shape $full $script:KitV4LastKeepBase (Get-KitLocalPlanSlot $Place $Player)); Get-KitV4GameProcess $bp 120 } else { $null }
                }
            } catch { $why = $_.Exception.Message }
            if (-not $g -and $try -lt 2) { Start-Sleep -Seconds 2 }
        }
    } finally {
        foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
    }
    if (-not $g) { return @{ State = 'lost'; Game = $null; Why = "$who did not start again$(if ($why) { ": $why" } else { " (its run log: $($Layout.RunLog))" })" } }
    return @{ State = 'restarted'; Game = $g; Why = ''; Since = $since }
}

# Row 446: game 1 ($HostPid) restarted into its part (Restart-KitLocalSeatV4, player 1).
function Restart-KitLocalHostV4($Layout, [int]$HostPid, [int]$Port, [string]$Password, [int]$Fps, [hashtable]$Place,
        [int]$CloseSeconds = 20, [scriptblock]$Close = $null, [scriptblock]$Launch = $null, [int]$LetGoSeconds = 120, [int]$VramMB = 0,
        [scriptblock]$Say = $null) {
    return (Restart-KitLocalSeatV4 $Layout 1 $HostPid $Port $Password $Fps $Place -CloseSeconds $CloseSeconds -Close $Close -Launch $Launch -LetGoSeconds $LetGoSeconds -VramMB $VramMB -Say $Say)
}

# Row 508: a restarted game 1 is waited for (Wait-KitV4LocalHost) before any other game starts; one that closed fails
# them all, as 'lost' and as Add-KitLocalCoop does on v3. $PlaceSeconds / $Settle: Add-KitLocalCoop's (tests).
# Row R2 (Place the windows): every running seat (game 1 with $HostPid, 2-4 also past $Players) is judged against its
# run-shape.txt (Get-KitLocalSeatShape, Test-KitLocalReshape, Get-KitLocalReshapePlan). $Reshape '' (a first press, Start
# missing games): nothing is restarted; the seats that need it go in restart= (1 in it: every running seat, the whole
# session). $Reshape "1,2" (the seats the player confirmed after saving): those of restart= it names are restarted (seat 1:
# Restart-KitLocalHostV4, waited for, then every running seat 2-4 in order, whatever its own verdict); a seat that newly
# needs it is only asked again. -KeepHost (the launcher runs inside game 1's job): seat 1 is never restarted (notrefit=1).
# -PlaceOnly (game 1's module after a seat came back from Longshot's own restart): the running games are moved to their
# parts and nothing else: no start, no restart, no result file. $Launch, $Close: Restart-KitLocalSeatV4's (tests).
# Result: started= running= (<= $Players) failed= problem= restart= restarted= lost= notrefit=.
# fix-local-games-vram-over-allowance-0144: writes $ShareMB to the vram-share.txt of each running seat of $Seats (1 = game 1)
# whose game reads the kit's file (kit-paths.ps1 Test-KitV4VramFileOurs) and whose player set no RX_VK_TEST_VRAM_MB of their
# own. Returns the seats written. Nothing for no share (no card read, or one game).
function Set-KitV4RunningVramShare($Install, [int[]]$Seats, [int]$ShareMB) {
    if ($ShareMB -le 0 -or $script:KitLocalVramAtLoad) { return @() }
    $out = @()
    foreach ($p in @($Seats)) {
        $prof = Get-KitV4ProfileDir $Install $p
        $gameDir = ''
        try { $gameDir = (Get-KitV4Layout $Install $prof).GameDir } catch { }
        if (-not (Test-KitV4VramFileOurs $prof $gameDir)) { continue }
        if (Test-KitLocalVramOwn (Get-KitLocalEnvFiles $prof $gameDir)) { continue }
        if (Set-KitV4VramShare $prof $ShareMB) { $out += $p }
    }
    return $out
}

function Add-KitLocalCoopV4([string]$Kit, $Install, [int]$Players, [int]$Port, [string]$Password, [int]$HostPid, [string]$Result, [switch]$Restart,
        [int]$PlaceSeconds = 120, [int]$Settle = 10, [string]$Reshape = '', [switch]$KeepHost, [switch]$PlaceOnly,
        [scriptblock]$Launch = $null, [scriptblock]$Close = $null) {
    $script:KitLocalPad1 = ''   # (set once the controllers are claimed: Get-KitLocalPad1Line)
    $Players = [math]::Max(2, [math]::Min(4, $Players))   # (profiles B-D only, as the v3 path)
    $running = @(Get-KitV4LocalRunning $Install $Players)
    # (a part of the screen for every running game too, also one past $Players)
    $parts = [math]::Min(4, (@($running) + $Players | Measure-Object -Maximum).Maximum)
    # (window memory: each running seat's window-now.txt folded first, so a window the player moved is moved to where it
    # is. The player's Place the windows (every game 2..$Players runs, not the module's move-only order) forgets the
    # remembered places of the slots now: the setup's places again, and they hold at the next start)
    $placePress = -not $PlaceOnly -and -not @(2..$Players | Where-Object { $running -notcontains $_ }).Count
    $place = Get-KitLocalLayout $parts -Kit $Kit -Profiles @(1..$parts | ForEach-Object { Get-KitV4ProfileDir $Install $_ }) -Forget:$placePress
    $ids = @{}
    try { $ids = Get-KitV4LocalRunningIds $Install $running } catch { }
    if ($PlaceOnly) {
        Move-KitLocalRunningSeats $Install $HostPid $running $ids $place
        return @()
    }
    # (fix-local-games-memory-share-0143: the games the session runs once these start, game 1 included; each one's share
    # of the card is said before a game opens, and under Longshot's floor none is started, Test-KitLocalVramRefused)
    $toStart = @(2..$Players | Where-Object { $running -notcontains $_ })
    $vram = Get-KitLocalVramVerdict (@(@(1) + $running + @(2..$Players) | Sort-Object -Unique).Count)
    if ($toStart.Count) {
        Write-KitLocalVramLine $vram
        if ($vram.Refuse) {
            Write-KitLocalLog $Kit @($vram.Line)
            $line = "started=`r`nrunning=$(@($running | Where-Object { $_ -le $Players }) -join ',')`r`nfailed=$($toStart -join ',')`r`nproblem=$($vram.Line)`r`n" +
                "restart=`r`nrestarted=`r`nlost=`r`nnotrefit=`r`n"
            if ($Result) { try { [System.IO.File]::WriteAllText($Result, $line) } catch { } }
            return @()
        }
    }
    # (fix-local-games-vram-over-allowance-0144, row 1542: the games that run already, game 1 started alone included, take
    # the session's share in play, from their vram-share.txt; a game the player holds to a value of their own is left alone)
    $held = @(Set-KitV4RunningVramShare $Install (@(@(1) + $running) | Sort-Object -Unique) $vram.Share)
    if ($held.Count) { Write-Host "Local co-op: the running game(s) $($held -join ', ') now keep to $($vram.Share) MB of video memory each too." }
    $fps = Get-KitLocalFps $Kit
    $script:KitLocalMusic = Get-KitLocalMusic $Kit   # (local_music: which games play the music, Set-KitLocalEnvironment)
    $l1 = Get-KitV4Layout $Install (Get-KitV4ProfileDir $Install 1)
    # (free memory for the games about to start, not the ones that run; hidden window: the log, and the page's problem line)
    $memory = Get-KitMemoryProblem @(2..$Players | Where-Object { $running -notcontains $_ }).Count
    if ($memory) { Write-Host $memory -ForegroundColor Yellow }
    $started = @(); $failed = @(); $games = @()
    $restarted = @(); $rGames = @(); $lostSeats = @()
    $began = Get-Date
    $problem = ''
    $script:KitLocalPadDir = Get-KitLocalV4PadDir $l1
    # (player 1 is locked here, unlike Add-KitLocalCoop's -Skip1: on v3 game 1 already runs with its controllers open and
    # is never started again, so its pad needs no claim. On v4 game 1 may be restarted below (Restart-KitLocalHostV4) and
    # its builder then opens the pads again, so player 1's pad is held in the table with the others until the windows are
    # placed, and no later game is given its number)
    $script:KitLocalPadNumbers = @(Lock-KitLocalPads $Kit $Players)
    $script:KitLocalPad1 = ConvertTo-KitLocalPad1 @($script:KitLocalPadNumbers)[0]   # (game 1 reads it: Get-KitLocalPad1Line)
    $host1 = $null   # (row 446: game 1 started again, its window placed before the others start: Wait-KitV4LocalHost)
    $lost = $false
    # (before game 1's restart: its module reads the session's games from it at its start, as Add-KitLocalCoop on v3;
    # players past $Players that run stay listed, so the page counts them)
    $last = @(@($Players) + $running | Measure-Object -Maximum)[0].Maximum   # (Write-KitLocalInstances numbers them from 2)
    try { Write-KitLocalInstances $l1.ModuleHome @(2..$last | ForEach-Object { Get-KitV4ProfileDir $Install $_ }) } catch { Write-Host "Local co-op: instances.txt not written: $($_.Exception.Message)" }
    # (R2: each running seat against the shape its builder was started with)
    $verdicts = @{}
    $judge = {
        param([int]$P, [int]$GamePid, [string]$GameDir)
        $new = ConvertTo-KitLocalSeatShape (Get-KitLocalPlayerShape $place $P $GameDir) (Get-KitLocalSlotFull $place $P)
        $v = Test-KitLocalReshape (Get-KitLocalSeatShape (Get-KitV4ProfileDir $Install $P) $GamePid) $new
        # (window memory: a seat at its player's own place, moved, resized or full-screened by hand, is never restarted
        # for it: moved to where it is)
        if ($v -eq 'restart' -and (Get-KitLocalPlanSlot $place $P).Own) { $v = 'move' }
        $v
    }
    if ($HostPid -gt 0) { $verdicts[1] = & $judge 1 $HostPid $l1.GameDir }
    foreach ($p in $running) { if ($ids[$p]) { $verdicts[$p] = & $judge $p ([int]$ids[$p]) $l1.GameDir } }
    $plan = Get-KitLocalReshapePlan $verdicts $running -KeepHost:($KeepHost -or $HostPid -le 0)
    $asked = @(ConvertFrom-KitLocalSeatList $Reshape)
    $do = @()
    if ($asked.Count) {
        if ($plan.Whole) { if ($asked -contains 1) { $do = @($plan.Want) } }   # (seat 1 newly needed and not confirmed: only asked)
        else { $do = @($plan.Want | Where-Object { $asked -contains $_ }) }
    }
    $ask = @($plan.Want | Where-Object { $do -notcontains $_ })
    if ($verdicts.Count) { Write-Host "Local co-op: refit $(@($verdicts.Keys | Sort-Object | ForEach-Object { "$($_)=$($verdicts[$_])" }) -join ' ')$(if ($ask) { "; to restart: $($ask -join ',')" })$(if ($do) { "; restarting: $($do -join ',')" })" }
    # (row 446's -Restart: game 1 started alone, restarted into its part when that part has a shape of its own; never with
    # -KeepHost, and a confirmed -Reshape decides instead)
    $old446 = $Restart -and -not $KeepHost -and -not $asked.Count -and $HostPid -gt 0 -and (Get-KitLocalPlayerShape $place 1 $l1.GameDir)['HOS_ASPECT']
    $sayWait = { param($t) Write-KitLocalWorking $Result $t }   # (a closed game's builder still working: Wait-KitV4BuilderLetGo)
    if ($HostPid -gt 0 -and ($old446 -or $do -contains 1)) {
        Write-KitLocalWorking $Result 'Restarting game 1...'
        $r = Restart-KitLocalHostV4 $l1 $HostPid $Port $Password $fps $place -Close $Close -Launch $Launch -VramMB $vram.Share -Say $sayWait
        Write-Host "Local co-op: game 1: $($r.State)$(if ($r.Why) { ": $($r.Why)" })"
        if ($r.State -eq 'restarted' -and $r.Again -and $old446) {
            # (a game 1 started alone that Longshot started again itself has no OOT_COOP_LOCAL_HOST: it does not host this
            # session, so no other game is started into it)
            $lost = $true
            $problem = 'Longshot started game 1 again by itself, without this session. No other game was started. Press Start the games in game 1 again.'
            Show-KitLocalProblem $Kit "Local co-op: $problem"
        } elseif ($r.State -eq 'restarted') {
            $host1 = $r.Game
            $hostSince = if ($r.Since) { $r.Since } else { Get-Date }
            if (-not (Wait-KitV4LocalHost $host1 $hostSince $place $PlaceSeconds $Settle)) {
                # (row 508: game 1 started again and closed at once: no host for the others, as 'lost')
                $lost = $true
                $closedLines = @(Get-KitLocalClosedLine 1 $host1 $l1.GameExe $hostSince $l1.RunLog -Layout v4)
                Write-KitLocalLog $Kit $closedLines
                $problem = "$($closedLines -join ' ') No other game was started. Start Squadala.bat again to play."
                Show-KitLocalProblem $Kit "Local co-op: game 1 closed after its restart. $problem"
                $host1 = $null
            } else { $restarted += 1 }
        } elseif ($r.State -eq 'lost') {
            # (no host for the others, so none is started; nobody's page is left to say it: the screen and the kit's log)
            $lost = $true
            $problem = "$($r.Why) No other game was started. Start Squadala.bat again to play."
            Show-KitLocalProblem $Kit "Local co-op: game 1 closed to restart and did not start again. $problem"
        } elseif ($r.Why) { $problem = $r.Why }
        if ($lost) { $lostSeats += 1 }
    }
    # (seats 2-4 in start order: a confirmed restart of a running seat (with seat 1's: only once game 1 is back), a fresh
    # start of a missing one up to $Players)
    $saved = @{}
    foreach ($k in $script:KitLocalRunKeys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k) }
    try {
        for ($p = 2; $p -le 4; $p++) {
            if ($running -contains $p) {
                if ($lost -or $do -notcontains $p -or ($plan.Whole -and -not $host1)) { continue }
                $r = $null
                Write-KitLocalWorking $Result "Restarting game $p..."
                try {
                    $lp = Get-KitV4Layout $Install (Get-KitV4ProfileDir $Install $p) -Fresh
                    $r = Restart-KitLocalSeatV4 $lp $p ([int]$ids[$p]) $Port $Password $fps $place -Close $Close -Launch $Launch -Kit $Kit -VramMB $vram.Share -Say $sayWait
                } catch { $r = @{ State = 'kept'; Game = $null; Why = "Game $p was not restarted: $($_.Exception.Message)" } }
                Write-Host "Local co-op: game $($p): $($r.State)$(if ($r.Why) { ": $($r.Why)" })"
                if ($r.State -eq 'restarted') { $restarted += $p; $rGames += $r.Game }
                elseif ($r.State -eq 'lost') { $lostSeats += $p; if (-not $problem) { $problem = $r.Why } }
                elseif ($r.Why -and -not $problem) { $problem = $r.Why }
                continue
            }
            if ($p -gt $Players) { continue }
            if ($lost) { $failed += $p; continue }
            $g = $null
            Write-KitLocalWorking $Result "Getting game $p ready..."   # (its profile and mods: the first time, a copy)
            try {
                $lp = Get-KitV4Layout $Install (Initialize-KitV4LocalProfile $Install $p) -Fresh
                Write-KitLocalPlayer $lp.ProfileCoopDir $Kit $p $Port $Password $fps -V4 -Pad $script:KitLocalPadNumbers[$p - 1]
                $shape = Get-KitLocalPlayerShape $place $p $l1.GameDir
                $full = Get-KitLocalSlotFull $place $p
                Set-KitLocalEnvironment $p $Port $Password $fps $shape -ProfileDir $lp.Profile -VramMB $vram.Share -GameDir $lp.GameDir
                Write-KitLocalWorking $Result "Starting game $p..."
                $b = Start-KitV4Play $lp (Get-KitV4LocalSet $p $fps -Full:$full)
                if ($b) { [void](Save-KitLocalSeatShape $lp.Profile $b $shape $full $script:KitV4LastKeepBase (Get-KitLocalPlanSlot $place $p)); $g = Get-KitV4GameProcess $b 120 }
            } catch { if (-not $problem) { $problem = "Player $p's game did not start: $($_.Exception.Message)" } }
            if ($g) { $started += $p; $games += $g } else { $failed += $p }
        }
    } finally {
        foreach ($k in $saved.Keys) { [Environment]::SetEnvironmentVariable($k, $saved[$k]) }
    }
    # (game 1's window and the running games' into their parts, as Add-KitLocalCoop does (a restarted or lost seat is not
    # its old process any more); then the started and restarted ones, each in its player's part. Row 508: a game that
    # closed before its window showed is failed (started) or lost (restarted), not placed)
    $skip = @($restarted + $lostSeats)
    if ($host1 -or $lost) { $skip += 1 }
    Move-KitLocalRunningSeats $Install $HostPid $running $ids $place $skip
    $placeG = @($games + $rGames); $placeWho = @($started + @($restarted | Where-Object { $_ -ne 1 }))
    if ($placeG) {
        Write-KitLocalWorking $Result 'Placing the windows...'
        $gone = @((Set-KitLocalWindows $placeG 120 $place $placeWho).Closed)
        if ($gone) {
            $said = @()
            foreach ($p in $gone) {
                $lp = Get-KitV4Layout $Install (Get-KitV4ProfileDir $Install $p)
                $cl = @(Get-KitLocalClosedLine $p $placeG[[array]::IndexOf($placeWho, $p)] $lp.GameExe $began $lp.RunLog -Layout v4)
                foreach ($l in $cl) { Write-Host $l }
                $said += $cl
            }
            $keep = @(); $keepG = @()
            for ($i = 0; $i -lt $started.Count; $i++) { if ($gone -notcontains $started[$i]) { $keep += $started[$i]; $keepG += $games[$i] } }
            $failed = @($failed + @($gone | Where-Object { $started -contains $_ }) | Sort-Object -Unique); $started = $keep; $games = $keepG
            $lostSeats = @($lostSeats + @($gone | Where-Object { $restarted -contains $_ }) | Sort-Object -Unique)
            $restarted = @($restarted | Where-Object { $gone -notcontains $_ })
            $problem = ($said -join ' ')
            Show-KitLocalProblem $Kit (($problem -replace '[\r\n]+', ' ').Trim())
        }
    }
    if (-not $problem) { $problem = $memory }
    $problem = ($problem -replace '[\r\n]+', ' ').Trim()
    Unlock-KitLocalPads $Kit   # (after the windows are placed)
    $line = "started=$($started -join ',')`r`nrunning=$(@($running | Where-Object { $_ -le $Players }) -join ',')`r`nfailed=$($failed -join ',')`r`nproblem=$problem`r`n" +
        "restart=$($ask -join ',')`r`nrestarted=$($restarted -join ',')`r`nlost=$($lostSeats -join ',')`r`nnotrefit=$(@($plan.NotRefit) -join ',')`r`n" + (Get-KitLocalPad1Line)
    if ($Result) { try { [System.IO.File]::WriteAllText($Result, $line) } catch { } }
    return @($games + @($rGames))
}

# Started from game 1 (its Local co-op page, Start the games / Start missing games: the module runs
# local-coop-start.ps1): game 1 runs already and hosts the session on $Port with $Password; the games of players 2 to
# $Players that do not run are started into it, as Start-KitLocalCoop starts them (the same folders, files, controllers,
# frame cap), and placed in their part of the screen, as are game 1 and every game that runs (Set-KitLocalRunningWindow).
# A game that runs already is not started again (its player is in, or joins again from its own menu). $Result gets what
# happened, for the game's page: started=2,3 / running=4 / failed=... / problem=<one line>. Returns the started games.
# -Restart (row 446): game 1 is restarted first with its part's shape (Restart-KitLocalHost), then the others start.
# Row 508: a game that closed right after its start (during the next one's wait, or $Settle s after the last start) moves
# from started to failed, with Get-KitLocalClosedLine's line as the problem and in logs\local-coop.log; a restarted game 1
# that closes during its wait starts nothing more (as 'lost'). $Launch: tests (Start-KitLocalGame's).
function Add-KitLocalCoop([string]$Kit, [string]$Exe, [int]$Players, [int]$Port, [string]$Password, [int]$HostPid, [string]$Result,
        [switch]$Restart, [int]$Pause = 12, [scriptblock]$Launch = $null, [int]$Settle = 10, [int]$PlaceSeconds = 120,
        [string]$Reshape = '', [switch]$KeepHost, [switch]$PlaceOnly) {
    $script:KitLocalPad1 = ''   # (set once the controllers are claimed: Get-KitLocalPad1Line)
    if ((Split-Path -Leaf $Exe) -ieq 'longshot-game.exe') {
        $v4 = Get-KitV4Install
        if ($v4) { return @(Add-KitLocalCoopV4 $Kit $v4 $Players $Port $Password $HostPid $Result -Restart:$Restart -PlaceSeconds $PlaceSeconds -Settle $Settle -Reshape $Reshape -KeepHost:$KeepHost -PlaceOnly:$PlaceOnly) }
    }
    # (R2: v3 has no Longshot restart, so no game comes back at an old place: -PlaceOnly does nothing; -Reshape and
    # -KeepHost are Longshot 4's)
    if ($PlaceOnly) { return @() }
    $game = Split-Path -Parent $Exe
    $Players = [math]::Max(2, [math]::Min(4, $Players))
    $ids = Get-KitLocalRunningIds $game
    $running = @($ids.Keys | Sort-Object)
    $fps = Get-KitLocalFps $Kit
    $script:KitLocalMusic = Get-KitLocalMusic $Kit   # (local_music: which games play the music, Set-KitLocalEnvironment)
    # (fix-local-games-memory-share-0143: the games the session runs once these start, game 1 included; each one's share
    # of the card is said before a game opens, and under Longshot's floor none is started, Test-KitLocalVramRefused)
    $toStart = @(2..$Players | Where-Object { $running -notcontains $_ })
    $vram = Get-KitLocalVramVerdict (@(@(1) + $running + @(2..$Players) | Sort-Object -Unique).Count)
    if ($toStart.Count) {
        Write-KitLocalVramLine $vram
        if ($vram.Refuse) {
            Write-KitLocalLog $Kit @($vram.Line)
            if ($Result) { try { [System.IO.File]::WriteAllText($Result, "started=`r`nrunning=$(@($running | Where-Object { $_ -le $Players }) -join ',')`r`nfailed=$($toStart -join ',')`r`nproblem=$($vram.Line)`r`n") } catch { } }
            return @()
        }
    }
    $folders = @()
    $want = @()
    $cannot = @()   # (a player whose folder does not show the game's: not started, failed)
    # (fix-local-pad-assign-0151: player 1 is claimed too, as on v4: game 1 runs with its controllers open, so its pad keeps
    # the number game 1 gave it, no later game is given that number, and game 1 is told it: Get-KitLocalPad1Line)
    $script:KitLocalPadNumbers = @(Lock-KitLocalPads $Kit $Players)
    $script:KitLocalPad1 = ConvertTo-KitLocalPad1 @($script:KitLocalPadNumbers)[0]
    $problem = ''
    $note = ''   # (what Sync says and the game starts anyway: said only when nothing failed)
    for ($p = 2; $p -le $Players; $p++) {
        $inst = Join-Path (Join-Path $game 'local-players') "player$p"
        $folders += $inst
        if ($running -contains $p) { continue }
        Write-KitLocalWorking $Result "Getting game $p ready..."
        foreach ($l in @(Sync-KitLocalInstance $game $inst)) { Write-Host $l; if (-not $note) { $note = $l } }
        Write-KitLocalPlayer $inst $Kit $p $Port $Password $fps -Pad $script:KitLocalPadNumbers[$p - 1]
        $blind = @(Test-KitLocalLinks $game $inst)
        if ($blind) { $blind | ForEach-Object { Write-Host $_ }; $problem = $blind[0]; $cannot += $p; continue }
        $want += $p
    }
    # (players past $Players that run stay listed, so collect-logs still takes their logs)
    foreach ($r in $running) { if ($r -gt $Players) { $folders += (Join-Path (Join-Path $game 'local-players') "player$r") } }
    Write-KitLocalInstances $game $folders
    $ram = 0
    try { $ram = [math]::Round(((Get-CimInstance Win32_ComputerSystem -ErrorAction Stop).TotalPhysicalMemory) / 1GB) } catch { }
    $slow = if ($ram -and $ram -lt $script:KitGameMemoryGB * $Players) { "This PC has $ram GB of RAM for $Players games: it may run slowly." } else { '' }
    # (free memory for the games about to start, not the ones that run: said instead, it is the one that closes a game)
    $memory = Get-KitMemoryProblem @(2..$Players | Where-Object { $running -notcontains $_ }).Count
    if ($memory) { Write-Host $memory -ForegroundColor Yellow; $slow = $memory }
    $started = @(); $failed = @($cannot); $games = @()
    $saved = @{}
    foreach ($k in $script:KitLocalRunKeys) { $saved[$k] = [Environment]::GetEnvironmentVariable($k) }
    # (a part of the screen for every running game too, also one past $Players)
    $parts = [math]::Min(4, (@($running) + $Players | Measure-Object -Maximum).Maximum)
    $layout = Get-KitLocalLayout $parts -Kit $Kit
    $host1 = $null   # (row 446: game 1 started again, its window placed with the others)
    # (no restart when player 1's part has no shape of its own: it would change nothing)
    if ($Restart -and $HostPid -gt 0 -and (Get-KitLocalPlayerShape $layout 1 $game)['HOS_ASPECT']) {
        Write-KitLocalWorking $Result 'Restarting game 1...'
        $r = Restart-KitLocalHost $Exe $HostPid $Port $Password $fps $layout -VramMB $vram.Share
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
            Write-KitLocalWorking $Result "Starting game $p..."
            if ($last -and (Wait-KitLocalPastPrompts $last.Game $last.Folder $last.Since $Pause) -eq 'exited') {
                $cl = @(Get-KitLocalClosedLine $last.Player $last.Game $last.Exe $last.Since -Layout v3)
                foreach ($l in $cl) { Write-Host $l }
                Write-KitLocalLog $Kit $cl
                $closedSaid += $last.Player
                if (-not $problem) { $problem = $cl -join ' ' }
            }
            Set-KitLocalEnvironment $p $Port $Password $fps (Get-KitLocalPlayerShape $layout $p (Split-Path -Parent $exeN)) -VramMB $vram.Share -GameDir (Split-Path -Parent $exeN)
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
    if ($Result) { try { [System.IO.File]::WriteAllText($Result, "started=$($started -join ',')`r`nrunning=$runningNow`r`nfailed=$($failed -join ',')`r`nproblem=$problem`r`n" + (Get-KitLocalPad1Line)) } catch { } }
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
            if ($Result) { try { [System.IO.File]::WriteAllText($Result, "started=$($started -join ',')`r`nrunning=$runningNow`r`nfailed=$($failed -join ',')`r`nproblem=$problem`r`n" + (Get-KitLocalPad1Line)) } catch { } }
            Show-KitLocalProblem $Kit $problem
        }
    }
    # The windows: every game of the session in its part of the screen, the running ones too. Game 1 started
    # alone keeps the picture's shape it started with (the game sets it at its start) unless it was restarted (-Restart,
    # row 446): kept, its picture fits its part with bars at two sides when the shapes differ.
    try {
        Initialize-KitLocalWin32
        $rects = $layout.Rects
        if ($HostPid -gt 0 -and -not $host1) { Set-KitLocalRunningWindow $HostPid 1 $layout }
        foreach ($p in $running) { Set-KitLocalRunningWindow $ids[$p] $p $layout }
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
    Unlock-KitLocalPads $Kit
    return $games
}
