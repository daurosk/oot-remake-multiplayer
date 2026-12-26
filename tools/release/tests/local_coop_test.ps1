# Tests for local co-op (tools/release/kit/scripts/local-coop.ps1: 2 to 4 games on one PC from Start Squadala).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\local_coop_test.ps1
# A made-up game folder in %TEMP% (no game, nothing started): the players question, the instance folders (links, copies,
# each player's own files, a rebuilt file linked again), each player's files for the session (coop.ini, coop-player.ini
# with the controller kept when the player chose one, longshot_options.ini), the frame cap, the variables each game
# starts with, the windows' places, and that play.ps1 and the kit use it. Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$release = Split-Path -Parent $PSScriptRoot
$scripts = Join-Path $release 'kit\scripts'
$env:KIT_FREE_MEMORY_GB = '999'   # (a CI runner short of memory must not fill the problem line)
. (Join-Path $scripts 'local-coop.ps1')
# (no card read, so the starts below are not refused by this PC's own card: the share tests set one)
$script:KitGpuMemoryOf = { @() }

$failed = 0
function Check([bool]$Ok, [string]$What) {
    if ($Ok) { Write-Host "ok   $What" } else { Write-Host "FAIL $What"; $script:failed++ }
}
function Write-File([string]$Path, [string]$Text) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Path) | Out-Null
    [System.IO.File]::WriteAllText($Path, $Text)
}
function Read-File([string]$Path) { if (Test-Path -LiteralPath $Path) { [System.IO.File]::ReadAllText($Path) } else { '<none>' } }
function Test-Link([string]$Path) { (Get-Item -LiteralPath $Path -Force).Attributes -band [System.IO.FileAttributes]::ReparsePoint }

$root = Join-Path $env:TEMP "oot-local-coop-test-$PID"
$kit = Join-Path $root 'kit'
$game = Join-Path $kit 'hookshot\game'
try {
    Write-File (Join-Path $kit 'coop-options.ini') "auto_rejoin = on`r`ncolor = red`r`n"
    Write-File (Join-Path $game 'longshot.exe') 'exe'
    Write-File (Join-Path $game 'hookshot_coop.dll') 'module'
    Write-File (Join-Path $game 'image.bin') 'image'
    Write-File (Join-Path $game 'longshot_options.ini') "fullscreen=1`r`nframe_rate_cap=2`r`ndiscord_status=1`r`nmouse_camera=1`r`nvsync=1`r`n"
    Write-File (Join-Path $game 'longshot_pipeline_states.bin') 'cache'
    Write-File (Join-Path $game 'coop.ini') "name = Saria`r`n"
    Write-File (Join-Path $game 'coop-saves.ini') 'solo'
    Write-File (Join-Path $game 'coop-character.txt') 'solo'
    Write-File (Join-Path $game 'player-key.txt') "p1key`r`n"
    Write-File (Join-Path $game 'romfs\a.txt') 'romfs'
    Write-File (Join-Path $game 'mods\m.txt') 'mod'
    Write-File (Join-Path $game 'user\save\host.sav') 'x'
    Write-File (Join-Path $game 'logs\longshot_log.txt') 'p1 log'

    # --- How many players ---
    # (design-local-coop-layouts phase 2: a key asks through the setup window; here a fake one. 'throw' = no window
    # possible, so the console question comes as before.)
    . (Join-Path $scripts 'local-setup.ps1')
    $script:setupCalls = 0; $script:setupGive = 'throw'; $script:setupStart = $null; $script:setupProblems = @()
    function Show-KitLocalSetup([string]$Kit, [hashtable]$Start, [string[]]$Problems = @(), [object[]]$Monitors = $null) {
        $script:setupCalls++; $script:setupStart = $Start; $script:setupProblems = @($Problems)
        if ("$($script:setupGive)" -eq 'throw') { throw 'no window (test)' }
        return $script:setupGive
    }
    $env:OOT_COOP_LOCAL_PLAYERS = '3'
    Check ((Read-KitLocalPlayers $kit) -eq 3) 'players: OOT_COOP_LOCAL_PLAYERS answers without asking'
    $env:OOT_COOP_LOCAL_PLAYERS = '7'
    $n = Read-KitLocalPlayers $kit
    Check ($n -ge 1 -and $n -le 4) "players: a number past 4 is not taken ($n)"
    Remove-Item env:OOT_COOP_LOCAL_PLAYERS
    Check ((Get-KitLocalPlayersLast $kit) -eq 1) 'players: 1 the first time'
    Write-File (Join-Path $kit 'hookshot\local-players.txt') "2`r`n"
    Check ((Get-KitLocalPlayersLast $kit) -eq 2) 'players: the last count is remembered'
    Write-File (Join-Path $kit 'hookshot\local-players.txt') "9`r`n"
    Check ((Get-KitLocalPlayersLast $kit) -eq 1) 'players: a damaged file is 1'
    Write-File (Join-Path $kit 'hookshot\local-players.txt') "2`r`n"
    if (-not (Test-KitLocalConsole)) {
        Check ((Read-KitLocalPlayers $kit) -eq 1) 'players: an unattended start (no console) is 1 player, not the remembered 2'
    }
    # C2-2 (owner, 0.12.0): a key never starts more games by itself; only the question's answer does, and only the answer
    # is written. A solo start asks nothing and waits for nothing.
    $lpFile = Join-Path $kit 'hookshot\local-players.txt'
    $key = { param($c, $k) [pscustomobject]@{ KeyChar = $c; Key = $k } }
    $two = { & $key '2' 'D2' }.GetNewClosure()
    $none = { $null }
    Remove-Item -LiteralPath $lpFile -Force
    $t = [Diagnostics.Stopwatch]::StartNew()
    Check ((Read-KitLocalPlayers $kit 15 $two @()) -eq 1) 'players: a solo start (nothing pressed, no last answer) is 1, the question is not asked'
    Check ($t.ElapsedMilliseconds -lt 1000) "players: a solo start waits for nothing ($($t.ElapsedMilliseconds) ms)"
    Check (-not (Test-Path -LiteralPath $lpFile)) 'players: a solo start writes nothing'
    Check ((Read-KitLocalPlayers $kit 1 $none @('2')) -eq 1) 'players: a stray 2 pressed during the start and no answer -> 1 game'
    Check (-not (Test-Path -LiteralPath $lpFile)) 'players: a stray digit with no answer is never saved'
    Check ((Read-KitLocalPlayers $kit 1 $two @('x', '1')) -eq 1) 'players: other keys or 1 pressed during the start do not ask'
    $three = { & $key '3' 'D3' }.GetNewClosure()
    Check ((Read-KitLocalPlayers $kit 5 $three @('3')) -eq 3) 'players: 3 pressed, then 3 answered -> 3 games'
    Check ((Get-KitLocalPlayersLast $kit) -eq 3 -and -not (Test-Path -LiteralPath $lpFile)) 'players: the answer is written (coop-options.ini local_players; local-players.txt no more)'
    Check ((Read-KitLocalPlayers $kit 1 $none @()) -eq 1) 'players: last answer 3, no answer this start -> 1 game (a start with no answer is 1, always)'
    $enter = { & $key ([char]13) 'Enter' }.GetNewClosure()
    Check ((Read-KitLocalPlayers $kit 5 $enter @()) -eq 1) 'players: last answer 3, Enter -> 1 game'
    Check ((Get-KitLocalPlayersLast $kit) -eq 3) 'players: last answer 3 and no key: no question at all (phase 2), the count kept'
    Write-File (Join-Path $kit 'coop-options.ini') "local_players = 1`r`n"
    Check ((Read-KitLocalPlayers $kit 5 $two @()) -eq 1) 'players: last answer 1 -> not asked again (solo)'
    $nKey = { & $key 'n' 'N' }.GetNewClosure()
    Write-File $lpFile "2`r`n"
    Check ((Read-KitLocalPlayers $kit 5 $nKey @()) -eq 1) 'players: N -> 1 game'
    $env:OOT_COOP_LOCAL_PLAYERS = '2'
    Check ((Read-KitLocalPlayers $kit 1 $none @()) -eq 2) 'players: OOT_COOP_LOCAL_PLAYERS still answers outright'
    Remove-Item env:OOT_COOP_LOCAL_PLAYERS
    $lc = Read-File (Join-Path $scripts 'local-coop.ps1')
    Check ($lc.Contains('[Console]::KeyAvailable') -and $lc -match 'function Read-KitLocalPlayersAnswer') 'players: keys pressed during the start only make it ask (Read-KitLocalPlayersAnswer)'
    $st = Read-File (Join-Path $scripts 'start.ps1')
    Check ($st.Contains('Show-KitLocalPlayersHint')) 'Start Squadala says at its start how to ask for local co-op'

    # --- Row 302: the 2 pressed while Squadala starts reaches the question, whatever reads keys in between ---
    # (the Character Select line at every start read it as "go on" and threw it away; so did the update and
    # problem-report questions and every "keys typed ahead" drain. They now hand each key to Save-KitLocalDigit.)
    . (Join-Path $scripts 'kit-paths.ps1')
    $pressedFile = Join-Path $kit 'hookshot\local-players-pressed.txt'
    $keys = { param([string[]]$Chars) $q = [System.Collections.Queue]::new(); foreach ($c in $Chars) { $q.Enqueue([pscustomobject]@{ KeyChar = $c; Key = $(if ($c -match "^[0-9]$") { "D$c" } else { $c.ToUpperInvariant() }) }) }; { if ($q.Count) { $q.Dequeue() } else { $null } }.GetNewClosure() }
    $startKept = { $env:OOT_COOP_LOCAL_PRESSED = $pressedFile; Remove-Item -LiteralPath $pressedFile -Force -ErrorAction SilentlyContinue }   # (as Show-KitLocalPlayersHint on a console)
    Remove-Item env:OOT_COOP_LOCAL_HINT_AT -ErrorAction SilentlyContinue
    Remove-Item -LiteralPath $lpFile -Force -ErrorAction SilentlyContinue
    # The cause, step by step: 2 pressed while the Character Select line waits (every start after its first answer).
    & $startKept
    Check (-not (Read-KitCharacterSelectToggle 'no' 1 $two)) 'row 302: a 2 at the Character Select line goes on (no change)'
    Check ((Read-File $pressedFile).Trim() -eq '2') 'row 302: ... and the 2 is kept for local co-op'
    Check ((Read-KitLocalPlayers $kit 5 $three @()) -eq 3) 'row 302: the kept 2 makes the question come (answered 3 -> 3 games)'
    Check (-not (Test-Path -LiteralPath $pressedFile) -and -not $env:OOT_COOP_LOCAL_PRESSED) 'row 302: the kept digit is taken once, and keeping ends at the question'
    Write-File $lpFile "1`r`n"
    & $startKept
    Check ((Clear-KitKeysAhead (& $keys @('x', '4', 'y'))) -eq 3) 'row 302: a drain of typed-ahead keys empties them all'
    Check ((Read-File $pressedFile).Trim() -eq '4') 'row 302: ... and keeps the local co-op digit among them'
    Check ((Read-KitLocalPlayers $kit 5 $nKey @()) -eq 1) 'row 302: a kept digit only asks; N answers 1 game (C2-2)'
    & $startKept
    Check (-not (Read-KitCharacterSelectAnswer 1 (& $keys @('3', 'N')))) 'row 302: the Character Select question takes its own N'
    Check ((Read-File $pressedFile).Trim() -eq '3') 'row 302: ... and keeps the 3 pressed before it'
    [void](Receive-KitLocalDigit)
    & $startKept
    [void](Clear-KitKeysAhead (& $keys @('1', 'x', '5')))
    Check (-not (Test-Path -LiteralPath $pressedFile)) 'row 302: 1, 5 and other keys are not kept'
    $env:OOT_COOP_LOCAL_PRESSED = ''
    Check (Save-KitLocalDigit ([pscustomobject]@{ KeyChar = '2'; Key = 'D2' })) 'row 302: a digit with no hint said is still a digit'
    Check (-not (Test-Path -LiteralPath $pressedFile)) 'row 302: ... but nothing is kept (no hint: solo only, no console or past the question)'
    Check ((Read-KitLocalPlayers $kit 5 $two @()) -eq 1) 'row 302: no digit kept, none waiting -> no question (solo waits for nothing)'
    # The short window on a quick start (the hint stays up Window s; a digit there asks too).
    $t = [Diagnostics.Stopwatch]::StartNew()
    Check ((Read-KitLocalPlayers $kit 5 $three @() 2) -eq 3) 'row 302: a 3 pressed in the quick-start window asks; answered 3 -> 3 games'
    Check ($t.ElapsedMilliseconds -lt 1500) "row 302: a digit ends the window at once ($($t.ElapsedMilliseconds) ms)"
    Write-File $lpFile "1`r`n"
    $t = [Diagnostics.Stopwatch]::StartNew()
    Check ((Read-KitLocalPlayers $kit 5 $none @() 1) -eq 1) 'row 302: no key in the window -> 1 game'
    Check ($t.ElapsedMilliseconds -ge 900 -and $t.ElapsedMilliseconds -lt 3000) "row 302: the window lasts its seconds ($($t.ElapsedMilliseconds) ms)"
    $env:OOT_COOP_LOCAL_HINT_AT = "$([DateTime]::UtcNow.Ticks)"
    $wl = Get-KitLocalWindowLeft
    Check ($wl -gt 2 -and $wl -le 3) "row 302: right after the hint the window has its 3 s ($wl)"
    $env:OOT_COOP_LOCAL_HINT_AT = "$([DateTime]::UtcNow.AddSeconds(-20).Ticks)"
    Check ((Get-KitLocalWindowLeft) -eq 0) 'row 302: a start with an update or a build is past the window (no wait)'
    Remove-Item env:OOT_COOP_LOCAL_HINT_AT
    Check ((Get-KitLocalWindowLeft) -eq 0) 'row 302: no hint said -> no window'

    # --- Phase 2 of design-local-coop-layouts: the setup window, L and S, OOT_COOP_LOCAL_SETUP, the v4 start ---
    $mk = { param($i, $x, $w, $h, $p) @{ Index = $i; Name = "\\.\DISPLAY$i"; Rect = @($x, 0, ($x + $w), $h); Work = @($x, 0, ($x + $w), ($h - 40)); Dpi = 96; Primary = $p } }
    $mon2 = @((& $mk 1 0 1920 1080 $true), (& $mk 2 1920 1920 1080 $false))
    $mon3 = @($mon2) + @(, (& $mk 3 3840 1920 1080 $false))
    $kit2 = Join-Path $root 'kit2'
    New-Item -ItemType Directory -Force -Path (Join-Path $kit2 'hookshot') | Out-Null
    &$startKept
    [void](Clear-KitKeysAhead (& $keys @('x', 'l')))
    Check ((Read-File $pressedFile).Trim() -eq 'L') 'phase 2: an L pressed while it starts is kept (upper case)'
    Check ((Receive-KitLocalDigit) -eq 'L') 'phase 2: ... and Receive-KitLocalDigit gives the key'
    &$startKept
    [void](Clear-KitKeysAhead (& $keys @('s')))
    Check ((Receive-KitLocalDigit) -eq 'S') 'phase 2: S kept too'
    Check (-not (Test-KitLocalSaved $kit2)) 'phase 2: no local_layout = no saved setup'
    $looks = @(@{ Name = 'Ann'; Color = 'blue' }, @{ Name = ''; Color = '' }, @{ Name = ''; Color = '' }, @{ Name = ''; Color = '' })
    $script:setupGive = @{ Players = 3; Split = $false; Layout = 'monitors'; Monitors = @('', '\\.\DISPLAY1', ''); Share = 'stacked'; Fit = '16:9'; Looks = $looks }
    $script:setupCalls = 0
    Check ((Read-KitLocalPlayers $kit2 1 $none @('L') 0 $mon3) -eq 3) 'phase 2: L with no saved setup = S: the window opens, its Start gives 3'
    Check ($script:setupCalls -eq 1 -and $script:setupStart.Players -eq 2 -and $script:setupStart.Layout -eq 'auto') 'phase 2: first time: pre-filled with 2 players and auto'
    $o = Read-File (Join-Path $kit2 'coop-options.ini')
    Check ((Test-KitLocalSaved $kit2) -and $o -match 'local_players = 3' -and $o -match 'local_layout = monitors' -and $o -match 'local_split = off' -and $o -match 'local_fit = 16:9') "phase 2: Start saves every key ($($o -replace "`r?`n", ' | '))"
    $st2 = Get-KitLocalSetupStart $kit2
    Check ($st2.Players -eq 3 -and $st2.Layout -eq 'monitors' -and $st2.Share -eq 'stacked' -and $st2.Fit -eq '16:9' -and @($st2.Monitors).Count -eq 2 -and $st2.Monitors[0] -eq '' -and $st2.Monitors[1] -eq '\\.\DISPLAY1') 'phase 2: saved keys read back (round trip, monitors by position)'
    Check ((Get-KitLocalSetupSummary $kit2) -eq '3 players, own monitor each') "phase 2: the hint's last setup ($(Get-KitLocalSetupSummary $kit2))"
    Check ($o -match '(?m)^color = blue' -and $env:LICHII_COOP_COLOR -eq 'blue') 'phase 2 round 2: player 1''s window tunic is the kit''s own color (game 1''s look file) and LICHII_COOP_COLOR for this start'
    $inst2 = Join-Path $root 'inst-p2b'
    Write-File (Join-Path $inst2 'coop.ini') "name = Old`r`ncolor = red`r`nlook_hair = 2`r`n"
    $script:KitLocalSetupLooks = @(@{ Name = ''; Color = '' }, @{ Name = 'Bo'; Color = 'purple' })
    Write-KitLocalPlayer $inst2 $kit2 2 27560 'pw' 0 -V4
    $ci = Read-File (Join-Path $inst2 'coop.ini'); $cp = Read-File (Join-Path $inst2 'coop-player.ini')
    Check ($ci -match 'name = Bo' -and $cp -match '(?m)^color = purple' -and $ci -match 'look_hair = 2') 'phase 2 round 2: player 2''s window name into its coop.ini, its tunic into its coop-player.ini (where a local game''s look is read, coop_title.cpp LookFile)'
    $script:KitLocalSetupLooks = @($looks)
    Write-KitLocalPlayer (Join-Path $root 'inst-p2') $kit2 2 27560 'pw' 0 -V4
    Check ((Read-File (Join-Path $root 'inst-p2\coop.ini')) -match 'name = Player 2') 'phase 2: an empty name keeps the player''s own (Player 2)'
    $script:KitLocalSetupLooks = $null
    $script:setupCalls = 0
    Check ((Read-KitLocalPlayers $kit2 1 $none @('L') 0 $mon3) -eq 3 -and $script:setupCalls -eq 0) 'phase 2: L with a saved setup and no Problems starts it, no window'
    $script:setupGive = $null
    Check ((Read-KitLocalPlayers $kit2 1 $none @('L') 0 $mon2) -eq 1) 'phase 2: L, a Problem (2 monitors for 3 on monitors): the window opens; Start alone -> 1'
    Check ($script:setupCalls -eq 1 -and @($script:setupProblems).Count -ge 1) "phase 2: ... with the Problem said ($(@($script:setupProblems) -join ' '))"
    $script:setupGive = @{ Players = 2; Split = $false; Layout = 'monitors'; Monitors = @(); Share = 'side'; Fit = 'fill'; Looks = $looks }
    $script:setupCalls = 0
    Check ((Read-KitLocalPlayers $kit2 1 $none @('s') 0 $mon3) -eq 2 -and $script:setupStart.Players -eq 3) 'phase 2: S opens the window with the saved count'
    Check ((Read-KitLocalPlayers $kit2 1 $none @('4') 0 $mon3) -eq 2 -and $script:setupStart.Players -eq 4) 'phase 2: 4 opens the window with 4'
    Check ((Read-KitLocalPlayers $kit2 1 $none @() 0 $mon3) -eq 1 -and $script:setupCalls -eq 2) 'phase 2: a saved setup and no key: 1 game, no window, no question'
    $env:OOT_COOP_LOCAL_SETUP = '1'
    $script:setupGive = $null
    Check ((Read-KitLocalPlayers $kit2 1 $none @() 0 $mon3) -eq 1 -and $script:setupCalls -eq 3) 'phase 2: OOT_COOP_LOCAL_SETUP=1 opens the window with nothing pressed; Esc -> 1'
    Show-KitLocalPlayersHint $kit2
    Check (-not $env:OOT_COOP_LOCAL_PRESSED -and -not $env:OOT_COOP_LOCAL_HINT_AT) 'phase 2: OOT_COOP_LOCAL_SETUP=1: no hint, no key kept'
    Remove-Item env:OOT_COOP_LOCAL_SETUP
    Write-File (Join-Path $kit2 'coop-options.ini') "local_players = 3`r`nlocal_layout = monitors`r`n"
    $env:OOT_COOP_LOCAL_PLAYERS = '3'
    $script:setupCalls = 0
    Check ((Read-KitLocalPlayers $kit2 1 $none @() 0 $mon3) -eq 3 -and $script:setupCalls -eq 0) 'phase 2: .bat 3 (OOT_COOP_LOCAL_PLAYERS), plan fine: 3, no window'
    Check ((Read-KitLocalPlayers $kit2 1 $none @() 0 $mon2) -eq 1 -and $script:setupCalls -eq 1) 'phase 2: .bat 3 with a Problem: the window opens (never launched blind)'
    Remove-Item env:OOT_COOP_LOCAL_PLAYERS
    Remove-Item env:LICHII_COOP_COLOR -ErrorAction SilentlyContinue   # (Save-KitLocalSetup's, above)
    $script:KitLocalSetupLooks = $null
    # Round 2 (review-fix-local-coop-layouts-p2 item 1): one plan for the window, Problems and the summary; split screen
    # only on the 0.13 game, never on Longshot 4.
    $kit3 = Join-Path $root 'kit3'
    Write-File (Join-Path $kit3 'coop-options.ini') "local_players = 3`r`nlocal_split = on`r`nlocal_layout = monitors`r`n"
    Check (-not (Test-KitLocalV4 $kit3)) 'round 2: a kit without longshot4\ is not Longshot 4'
    Check (@(Get-KitLocalProblems $kit3 3 $mon2).Count -eq 0) 'round 2: v3, split saved: one game, so 3 players on 2 monitors is no Problem'
    Check ((Get-KitLocalSetupSummary $kit3) -eq '3 players, split screen') "round 2: v3 summary with split ($(Get-KitLocalSetupSummary $kit3))"
    $sp = Get-KitLocalSetupPlan $mon2 (Get-KitLocalSetupStart $kit3)
    Check ($sp.Split -and @($sp.Plan.Slots).Count -eq 1) 'round 2: v3 split plan = one game on player 1''s monitor'
    $kitV = Join-Path $root 'kitV'
    Write-File (Join-Path $kitV 'coop-options.ini') "local_players = 3`r`nlocal_split = on`r`nlocal_layout = monitors`r`n"
    Write-File (Join-Path $kitV 'longshot4\Longshot.exe') 'exe'
    Write-File (Join-Path $kitV 'longshot4\squadala-program.json') '{ "made_for": "v4.0.0" }'
    Check (Test-KitLocalV4 $kitV) 'round 2: a kit with longshot4\Longshot.exe + squadala-program.json is Longshot 4'
    $stV = Get-KitLocalSetupStart $kitV
    Check ($stV.V4 -and -not $stV.Split) 'round 2: v4 window start: no split even with local_split = on saved'
    Check (@(Get-KitLocalProblems $kitV 3 $mon2).Count -ge 1) 'round 2: v4: split ignored, 3 games on 2 monitors is a Problem'
    Check ((Get-KitLocalSetupSummary $kitV) -eq '3 players, own monitor each') "round 2: v4 summary never says split ($(Get-KitLocalSetupSummary $kitV))"
    $env:OOT_COOP_LOCAL_SETUP = '1'
    $script:setupCalls = 0
    $script:setupGive = @{ Players = 2; V4 = $true; Split = $false; Layout = 'monitors'; Monitors = @(); Share = 'side'; Fit = 'fill'; Looks = $looks }
    Write-File (Join-Path $kitV 'coop-options.ini') "local_layout = monitors`r`n"
    Check ((Read-KitLocalPlayers $kitV 1 $none @() 0 $mon3) -eq 2 -and $script:setupStart.V4 -and -not $script:setupStart.Split) 'round 2: v4 start: the window is told Longshot 4 (no split offered)'
    $script:setupGive = @{ Players = 2; Split = $true; Layout = 'monitors'; Monitors = @(); Share = 'side'; Fit = 'fill'; Looks = $looks }
    [void](Read-KitLocalPlayers $kitV 1 $none @() 0 $mon3)
    Check ((Read-File (Join-Path $kitV 'coop-options.ini')) -notmatch 'local_split') 'round 2: a v4 start never saves local_split'
    Remove-Item env:OOT_COOP_LOCAL_SETUP
    Remove-Item env:LICHII_COOP_COLOR -ErrorAction SilentlyContinue
    $script:KitLocalSetupLooks = $null
    $ls = Read-File (Join-Path $scripts 'local-setup.ps1')
    Check ($ls -match 'Get-KitLocalSetupPlan \$Monitors \$c -V4' -and $ls -notmatch 'Get-KitLocalPlan ') 'round 2: the window draws the start''s own plan (Get-KitLocalSetupPlan), not one of its own'
    # The picture: each player's box is the plan's rect, scaled.
    $plan = Get-KitLocalPlan $mon2 3 @{ Layout = 'auto'; Share = 'stacked' }
    $pv = Get-KitLocalPreviewBoxes $mon2 $plan 400 120 8
    $okBoxes = $pv.Players.Count -eq 3
    foreach ($b in $pv.Players) {
        $r = $plan.Slots[$b.Player - 1].Rect
        $want = @([int][Math]::Round(8 + $r[0] * $pv.Scale), [int][Math]::Round(8 + $r[1] * $pv.Scale), [int][Math]::Round($r[2] * $pv.Scale), [int][Math]::Round($r[3] * $pv.Scale))
        if ((@($b.Box) -join ',') -ne ($want -join ',')) { $okBoxes = $false }
    }
    Check $okBoxes "phase 2: picture boxes = plan rects scaled ($(@($pv.Players | ForEach-Object { "P$($_.Player)=" + ($_.Box -join ',') }) -join ' '))"
    Check ($pv.Monitors.Count -eq 2 -and $pv.Monitors[1].Box[0] -gt $pv.Monitors[0].Box[0] -and ($pv.Monitors[1].Box[0] + $pv.Monitors[1].Box[2]) -le 392) 'phase 2: monitors drawn left to right inside the picture'
    $free = Get-KitLocalPreviewBoxes $mon2 (Get-KitLocalPlan $mon2 2 @{ Layout = 'free' }) 400 120
    Check (@($free.Players | Where-Object { $_.Free }).Count -eq 2) 'phase 2: free windows drawn as free boxes'
    # The v4 start (Round 4): longshot-install.ps1 Get-SquadalaV4LocalPlayers.
    . (Join-Path $scripts 'longshot-install.ps1')
    $kit3 = Join-Path $root 'kit3'
    New-Item -ItemType Directory -Force -Path (Join-Path $kit3 'hookshot') | Out-Null
    $env:OOT_COOP_LOCAL_SETUP = '1'
    $script:setupGive = @{ Players = 3; Split = $false; Layout = 'auto'; Monitors = @(); Share = 'side'; Fit = 'fill'; Looks = $looks }
    $script:setupCalls = 0
    Check ((Get-SquadalaV4LocalPlayers $kit3 -Ask) -eq 3 -and $script:setupCalls -eq 1) 'v4 (a): SETUP=1 -Ask -> the window, 3'
    $script:setupGive = $null
    Check ((Get-SquadalaV4LocalPlayers $kit3 -Ask) -eq 1) 'v4 (a): Esc -> 1'
    $script:setupCalls = 0
    Check ((Get-SquadalaV4LocalPlayers $kit3) -eq 1 -and $script:setupCalls -eq 0) 'v4 (b): no -Ask (kit mode, restart): 1, no window'
    Remove-Item env:OOT_COOP_LOCAL_SETUP
    $env:OOT_COOP_LOCAL_PLAYERS = '3'
    Check ((Get-SquadalaV4LocalPlayers $kit3 -Ask) -eq 3 -and (Get-SquadalaV4LocalPlayers $kit3) -eq 3 -and $script:setupCalls -eq 0) 'v4 (c): .bat 3 -> 3 (with and without -Ask), no window'
    Check ((Get-SquadalaV4LocalPlayers $kit3 -Restart) -eq 1 -and $script:setupCalls -eq 0) 'v4 (c2): a restart from the game''s menu with OOT_COOP_LOCAL_PLAYERS=3 inherited -> 1 game, as v3 (fix-v4-local-restart)'
    Remove-Item env:OOT_COOP_LOCAL_PLAYERS
    $liText = Read-File (Join-Path $scripts 'longshot-install.ps1')
    $fnAt = $liText.IndexOf('function Get-SquadalaV4LocalPlayers'); $fnEnd = $liText.IndexOf('function Invoke-SquadalaV4Start')
    $outside = $liText.Substring(0, $fnAt) + $liText.Substring($fnEnd)
    $outside = @($outside -split "`r?`n" | Where-Object { $_ -notmatch '^\s*#' }) -join "`n"   # (code, not comments)
    Check ($fnAt -ge 0 -and -not $outside.Contains('OOT_COOP_LOCAL_PLAYERS') -and $liText.Contains('$players = Get-SquadalaV4LocalPlayers $Kit -Ask:$AskLocal -Restart:$Restart')) 'v4 (d): longshot-install.ps1 reads OOT_COOP_LOCAL_PLAYERS only in Get-SquadalaV4LocalPlayers'
    $playText = Read-File (Join-Path $scripts 'play.ps1')
    Check ($playText.Contains('Invoke-SquadalaV4Start $kit $v4 -Repair:$Repair -AskLocal:(-not $env:OOT_COOP_TEST_KIT -and $RestartOf -le 0) -Restart:($RestartOf -gt 0)')) 'v4 (d): play.ps1 asks on v4 with the kit-mode and restart guard, and a restart starts one game'
    # fix-win-delta-wire: a kit with the release's list only (make_kit_hookshot -Builders) is a Longshot 4 kit too
    $kitL = Join-Path $root 'kit-list'
    Write-File (Join-Path $kitL 'scripts\squadala-builders.json') ('{"v": 1, "url": "https://example.invalid/", "platforms": {"windows-x64": {"program": "Longshot.exe", "full": {"sha256": "' + ('a' * 64) + '"}}}}')
    Check ((Test-KitLocalV4 $kitL) -and -not (Test-KitLocalV4 $kit3)) 'v4 (e): a kit with only scripts\squadala-builders.json is a Longshot 4 kit; one with neither is not'
    $lsText = Read-File (Join-Path $scripts 'local-setup.ps1')
    Check ($lsText.Contains('$f.AcceptButton = $go') -and $lsText.Contains('$f.CancelButton = $alone') -and $lsText.Contains('$f.TopMost = $true; $f.Activate(); $f.TopMost = $false')) 'phase 2: the window: Enter = Start, Esc = Start alone, opens in front'
    $mkText = Read-File (Join-Path $release 'make_kit_hookshot.ps1')
    $kitList = if ($mkText -match '(?s)\$KitScripts = @\((.*?)\)\r?\n') { $Matches[1] } else { '' }
    # (every file of the kit's scripts\ a kit script names on a line with $PSScriptRoot: Join-Path $PSScriptRoot 'x.ps1', a
    # foreach ($f in 'a.ps1', 'b.ps1') { . (Join-Path $PSScriptRoot $f) } list, a .py/.txt/.cmd it reads or runs)
    $loaded = @(Get-ChildItem -LiteralPath $scripts -Filter '*.ps1' | ForEach-Object { (Read-File $_.FullName) -split "`r?`n" } | Where-Object { $_ -match '\$PSScriptRoot' } |
        ForEach-Object { [regex]::Matches($_, '''([\w.-]+\.(ps1|py|txt|cmd))''') | ForEach-Object { $_.Groups[1].Value } } | Sort-Object -Unique | Where-Object { Test-Path -LiteralPath (Join-Path $scripts $_) })
    Check ($loaded -contains 'longshot-install.ps1' -and $loaded -contains 'local-setup.ps1') "kit lists: the pin sees foreach lists and non-.ps1 loads ($($loaded.Count) files)"
    $notShipped = @($loaded | Where-Object { -not $kitList.Contains("'$_'") -and -not $mkText.Contains("scripts\$_") })
    Check ($kitList.Contains("'local-setup.ps1'") -and $notShipped.Count -eq 0) "phase 2: the kit ships every script a kit script loads from its own folder, local-setup.ps1 too (missing: $($notShipped -join ', '))"
    $script:setupGive = 'throw'
    if (Test-KitLocalConsole) {
        Write-File $pressedFile "2`r`n"
        $said = @(& { Show-KitLocalPlayersHint $kit } 6>&1 | ForEach-Object { "$_" }) -join ' '
        Check (-not (Test-Path -LiteralPath $pressedFile) -and $env:OOT_COOP_LOCAL_PRESSED -eq $pressedFile) 'row 302: the hint drops a start before''s digit and keeps from now'
        Check ($said.Contains('Multiplayer, Local co-op')) "row 302: the hint names the in-game way ($said)"
        $env:OOT_COOP_LOCAL_PRESSED = ''; Remove-Item env:OOT_COOP_LOCAL_HINT_AT -ErrorAction SilentlyContinue
    }
    Check ($lc.Contains('$($script:KitLocalInGame)') -and $script:KitLocalInGame -match 'the - menu, Multiplayer, Local co-op, Start the games') 'row 302: the hint and the window line name the in-game way'
    # Every key read of the start goes through the one helper: no other script throws typed-ahead keys away by itself.
    foreach ($f in @('kit-paths.ps1', 'play.ps1', 'problem-send.ps1', 'start.ps1')) {
        $txt = Read-File (Join-Path $scripts $f)
        Check (-not $txt.Contains('[void][Console]::ReadKey($true) }') -and -not $txt.Contains('[Console]::ReadKey($true) | Out-Null')) "row 302: $f throws no key away by itself (Clear-KitKeysAhead / Save-KitLocalDigit)"
    }
    $cm = Read-File (Join-Path $scripts 'console-mode.ps1')
    Check ($cm.Contains('return (Clear-KitKeysAhead)')) 'row 302: console-mode.ps1 Clear-KitTypedAhead keeps the digit too (with kit-paths.ps1)'
    $kp = Read-File (Join-Path $scripts 'kit-paths.ps1')
    Check ($kp.Contains('$env:OOT_COOP_LOCAL_PRESSED') -and $lc.Contains('$env:OOT_COOP_LOCAL_PRESSED = $file')) 'row 302: the keeper and the hint use the same file variable'
    Remove-Item -LiteralPath $lpFile -Force -ErrorAction SilentlyContinue

    # --- The instance folder ---
    $inst = Join-Path $game 'local-players\player2'
    $said = @(Sync-KitLocalInstance $game $inst)
    Check ($said.Count -eq 0) "instance: made without a problem ($($said -join ' | '))"
    Check ((Test-Link (Join-Path $inst 'romfs')) -and (Read-File (Join-Path $inst 'romfs\a.txt')) -eq 'romfs') 'instance: romfs is a junction to the game''s'
    Check ((Test-Link (Join-Path $inst 'mods'))) 'instance: mods is a junction'
    Check (-not (Test-Link (Join-Path $inst 'user')) -and -not (Test-Path (Join-Path $inst 'user\save\host.sav'))) 'instance: user is its own (no host save of player 1)'
    Check (-not (Test-Path (Join-Path $inst 'logs'))) 'instance: logs not linked (the game makes its own)'
    Check (-not (Test-Path (Join-Path $inst 'local-players'))) 'instance: local-players not linked into itself'
    Check ((Read-File (Join-Path $inst 'longshot.exe')) -eq 'exe' -and (Read-File (Join-Path $inst 'hookshot_coop.dll')) -eq 'module') 'instance: the exe and the module are there'
    Write-File (Join-Path $game 'image.bin') 'image changed in place'   # (a hard link shows the game's own bytes)
    Check ((Read-File (Join-Path $inst 'image.bin')) -eq 'image changed in place') 'instance: image.bin is a hard link, not a copy'
    foreach ($own in 'coop.ini', 'coop-saves.ini', 'coop-character.txt', 'player-key.txt') {
        Check (-not (Test-Path (Join-Path $inst $own)) -or (Read-File (Join-Path $inst $own)) -ne (Read-File (Join-Path $game $own))) "instance: $own is not player 1's"
    }
    Check ((Read-File (Join-Path $inst 'longshot_pipeline_states.bin')) -eq 'cache') 'instance: a file the game writes in place is copied'
    # A rebuild replaces the module: linked again at the next start.
    Remove-Item -LiteralPath (Join-Path $game 'hookshot_coop.dll')
    Write-File (Join-Path $game 'hookshot_coop.dll') 'module v2'
    [void](Sync-KitLocalInstance $game $inst)
    Check ((Read-File (Join-Path $inst 'hookshot_coop.dll')) -eq 'module v2') 'instance: a rebuilt module is linked again'
    # The copied cache is the instance's own after that.
    Write-File (Join-Path $inst 'longshot_pipeline_states.bin') 'mine'
    [void](Sync-KitLocalInstance $game $inst)
    Check ((Read-File (Join-Path $inst 'longshot_pipeline_states.bin')) -eq 'mine' -and (Read-File (Join-Path $game 'longshot_pipeline_states.bin')) -eq 'cache') 'instance: its own copy stays, the game''s untouched'

    # A junction that names another folder (the game moved, the kit copied): made again to this game's.
    $elsewhere = Join-Path $root 'old-game\romfs'
    Write-File (Join-Path $elsewhere 'a.txt') 'old place'
    [System.IO.Directory]::Delete((Join-Path $inst 'romfs'), $false)
    New-Item -ItemType Junction -Path (Join-Path $inst 'romfs') -Target $elsewhere | Out-Null
    $said = @(Sync-KitLocalInstance $game $inst)
    Check ((Read-File (Join-Path $inst 'romfs\a.txt')) -eq 'romfs' -and $said.Count -eq 0) "instance: a link to an old place is made again ($($said -join ' | '))"
    Check ((Read-File (Join-Path $elsewhere 'a.txt')) -eq 'old place') 'instance: the old place is left as it was'
    # A link whose folder is gone (the old game folder deleted): made again too.
    [System.IO.Directory]::Delete((Join-Path $inst 'mods'), $false)
    $gone = Join-Path $root 'gone-mods'
    New-Item -ItemType Directory -Path $gone | Out-Null
    New-Item -ItemType Junction -Path (Join-Path $inst 'mods') -Target $gone | Out-Null
    [System.IO.Directory]::Delete($gone, $false)
    $said = @(Sync-KitLocalInstance $game $inst)
    Check ((Read-File (Join-Path $inst 'mods\m.txt')) -eq 'mod') "instance: a link to a folder that is gone is made again ($($said -join ' | '))"

    # --- What player 2's game will see through its links (run local-coop-count-run: games 2 and 3 started with an
    # empty mods folder and stopped at their start) ---
    $blind = @(Test-KitLocalLinks $game $inst)
    Check ($blind.Count -eq 0) "links: every linked folder shows the game's ($($blind -join ' | '))"
    [System.IO.Directory]::Delete((Join-Path $inst 'mods'), $false)
    $empty = Join-Path $root 'empty-mods'
    New-Item -ItemType Directory -Path $empty | Out-Null
    New-Item -ItemType Junction -Path (Join-Path $inst 'mods') -Target $empty | Out-Null
    $blind = @(Test-KitLocalLinks $game $inst)
    Check ($blind.Count -eq 1 -and $blind[0] -match 'mods' -and $blind[0] -match 'shows 0 of the 1') "links: a mods link that shows nothing is said ($($blind -join ' | '))"
    [System.IO.Directory]::Delete((Join-Path $inst 'mods'), $false)
    [void](Sync-KitLocalInstance $game $inst)
    Check (@(Test-KitLocalLinks $game $inst).Count -eq 0) 'links: made again, all shown'

    # --- A folder of the instance's own, made before the game had one of that name (review: it stopped every start) ---
    Write-File (Join-Path $inst 'screenshots\mine.png') 'mine'
    Write-File (Join-Path $game 'screenshots\p1.png') 'p1'
    $said = @(Sync-KitLocalInstance $game $inst)
    Check ($said.Count -eq 1 -and $said[0] -match 'screenshots is a folder of its own') "own folder: kept and said ($($said -join ' | '))"
    Check ((Read-File (Join-Path $inst 'screenshots\mine.png')) -eq 'mine' -and -not (Test-Path (Join-Path $game 'screenshots\mine.png'))) 'own folder: its file is kept where it was'
    $blind = @(Test-KitLocalLinks $game $inst)
    Check ($blind.Count -eq 0) "own folder: one a start does not need stops nothing ($($blind -join ' | '))"
    # An empty one has nothing to keep: linked.
    New-Item -ItemType Directory -Path (Join-Path $inst 'texts') | Out-Null
    Write-File (Join-Path $game 'texts\t.txt') 'text'
    [void](Sync-KitLocalInstance $game $inst)
    Check ((Test-Link (Join-Path $inst 'texts')) -and (Read-File (Join-Path $inst 'texts\t.txt')) -eq 'text') 'own folder: an empty one becomes the link'
    # mods: a start needs it. Its own without the game's mods is said (and what to do); with them and more, it starts.
    [System.IO.Directory]::Delete((Join-Path $inst 'mods'), $false)
    Write-File (Join-Path $inst 'mods\other.txt') 'other'
    [void](Sync-KitLocalInstance $game $inst)
    $blind = @(Test-KitLocalLinks $game $inst)
    Check ($blind.Count -eq 1 -and $blind[0] -match 'shows 0 of the 1' -and $blind[0] -match 'folder of its own: move it') "own folder: mods without the game's mods is said ($($blind -join ' | '))"
    Write-File (Join-Path $inst 'mods\m.txt') 'mod'
    $blind = @(Test-KitLocalLinks $game $inst)
    Check ($blind.Count -eq 0) "own folder: mods with the game's and more starts ($($blind -join ' | '))"
    Remove-Item -LiteralPath (Join-Path $inst 'mods') -Recurse -Force
    # A link that is missing is still said, for any folder.
    [System.IO.Directory]::Delete((Join-Path $inst 'texts'), $false)
    $blind = @(Test-KitLocalLinks $game $inst)
    Check ($blind.Count -eq 2 -and ($blind -join ' ') -match 'mods' -and ($blind -join ' ') -match 'texts') "links: missing ones are said ($($blind -join ' | '))"
    [void](Sync-KitLocalInstance $game $inst)
    Check (@(Test-KitLocalLinks $game $inst).Count -eq 0) 'links: the missing ones are made, all shown'
    foreach ($n in 'screenshots', 'texts') {
        $l = Join-Path $inst $n
        if (Test-Link $l) { [System.IO.Directory]::Delete($l, $false) } else { Remove-Item -LiteralPath $l -Recurse -Force }
        Remove-Item -LiteralPath (Join-Path $game $n) -Recurse -Force
    }

    # --- Which player a running game is (its exe's folder); the pattern parses (it ended in one \ before) ---
    $lp = (Join-Path $game 'local-players') + '\'
    Check ((Get-KitLocalPlayerOfPath $lp (Join-Path $lp 'player3\longshot.exe')) -eq 3) 'running: local-players\player3\longshot.exe is player 3'
    Check ((Get-KitLocalPlayerOfPath $lp (Join-Path $lp 'PLAYER2\longshot.exe')) -eq 2) 'running: the folder''s case does not matter'
    Check ((Get-KitLocalPlayerOfPath $lp (Join-Path $lp 'player1\longshot.exe')) -eq 0) 'running: player1 is not one of the games it starts'
    Check ((Get-KitLocalPlayerOfPath $lp (Join-Path $lp 'player2x\longshot.exe')) -eq 0) 'running: player2x is not player 2'
    Check ((Get-KitLocalPlayerOfPath $lp (Join-Path $game 'longshot.exe')) -eq 0) 'running: game 1 is not a local player'
    Check ((Get-KitLocalPlayerOfPath $lp '') -eq 0) 'running: a process without a path'

    # --- Copies of this game folder never take the local players (review: robocopy follows the junctions) ---
    # start.ps1's move of the whole kit: no folder link followed, the players' own files kept.
    $st = Read-File (Join-Path $scripts 'start.ps1')
    Check ($st -match '& robocopy \$kitTop \$to /E /XJD') 'kit move: robocopy /XJD (no folder link followed)'
    $moved = Join-Path $root 'moved-kit'
    & robocopy $kit $moved /E /XJD /R:1 /W:1 /NFL /NDL /NJH /NJS /NP | Out-Null
    $mi = Join-Path $moved 'hookshot\game\local-players\player2'
    Check ($LASTEXITCODE -lt 8 -and (Test-Path (Join-Path $mi 'user')) -and -not (Test-Path (Join-Path $mi 'romfs')) -and (Test-Path (Join-Path $moved 'hookshot\game\romfs\a.txt'))) "kit move: the players' own folders, no copy of the linked game (robocopy $LASTEXITCODE)"

    # --- The player's files for the session ---
    Write-KitLocalPlayer $inst $kit 2 27561 'pw123' (Get-KitLocalFps $kit)
    $coop = Read-File (Join-Path $inst 'coop.ini')
    Check ($coop -match "server = 127\.0\.0\.1`r`nport = 27561`r`nname = Player 2`r`npassword = pw123") "coop.ini: the session and 'Player 2' ($coop)"
    $mine = Read-File (Join-Path $inst 'coop-player.ini')
    Check ((Get-KitLocalIniValue $mine 'LICHII_COOP_PAD') -eq '2' -and (Get-KitLocalIniValue $mine 'LICHII_COOP_KEYBOARD') -eq 'off') "coop-player.ini: pad 2, no keyboard ($mine)"
    Check ((Get-KitLocalIniValue $mine 'auto_rejoin') -eq '' -and (Get-KitLocalIniValue $mine 'color') -eq '') 'coop-player.ini: nothing of the kit''s (player 1''s colour stays theirs)'
    Check ((Read-File (Join-Path $inst 'coop-kit.txt')).Trim() -eq $kit) 'coop-kit.txt names the kit'
    $key = (Read-File (Join-Path $inst 'player-key.txt')).Trim()
    Check ($key -match '^[0-9a-f]{32}$' -and $key -ne 'p1key') 'player-key.txt: a key of its own'
    $ls = Read-File (Join-Path $inst 'longshot_options.ini')
    foreach ($kv in 'fullscreen=0', 'discord_status=0', 'mouse_camera=0', 'frame_rate_cap=2', 'vsync=1') {
        Check ($ls -match "(?m)^$kv\r?$") "longshot_options.ini: $kv (no local_fps: the player's own frame cap, uncapped as 0.11.12)"
    }
    Check ((Read-File (Join-Path $game 'longshot_options.ini')) -match 'fullscreen=1') 'longshot_options.ini: player 1''s own untouched'
    # What the player chose in the game stays: a name, a look, another controller.
    Write-File (Join-Path $inst 'coop.ini') "server = 127.0.0.1`r`nport = 1`r`nname = Mido`r`npassword = old`r`nlook_boots = black`r`ncolor = pink`r`n"
    Write-File (Join-Path $inst 'coop-player.ini') "# mine`r`nLICHII_COOP_PAD=4`r`nlook_hat = green`r`n"
    $key1 = $key
    Write-KitLocalPlayer $inst $kit 2 27562 'pw456' 60
    $coop = Read-File (Join-Path $inst 'coop.ini')
    Check ($coop -match 'name = Mido' -and $coop -match 'look_boots = black' -and $coop -match 'color = pink' -and $coop -match 'port = 27562' -and $coop -notmatch 'password = old') "coop.ini: the name and look kept, the session new ($coop)"
    $mine = Read-File (Join-Path $inst 'coop-player.ini')
    Check ((Get-KitLocalIniValue $mine 'LICHII_COOP_PAD') -eq '4' -and (Get-KitLocalIniValue $mine 'look_hat') -eq 'green') "coop-player.ini: the player's own controller and look kept ($mine)"
    Check ((Read-File (Join-Path $inst 'player-key.txt')).Trim() -eq $key1) 'player-key.txt: kept'
    Check ((Read-File (Join-Path $inst 'longshot_options.ini')) -match '(?m)^frame_rate_cap=0\r?$') 'longshot_options.ini: local_fps 60 is the console''s 60'
    Write-KitLocalPlayer $inst $kit 2 27562 'pw456' 30
    Check ((Read-File (Join-Path $inst 'longshot_options.ini')) -match '(?m)^frame_rate_cap=-1\r?$') 'longshot_options.ini: local_fps 30 is Longshot''s 30 FPS cap'

    # --- The frame cap ---
    Check ((Get-KitLocalFps $kit) -eq 0) 'local_fps: no cap of ours by default (uncapped, as 0.11.12)'
    Write-File (Join-Path $kit 'coop-options.ini') "# local_fps = 30`r`n"
    Check ((Get-KitLocalFps $kit) -eq 0) 'local_fps: the shipped commented line is no cap'
    Write-File (Join-Path $kit 'coop-options.ini') "local_fps = 30`r`n"
    Check ((Get-KitLocalFps $kit) -eq 30) 'local_fps = 30'
    Write-File (Join-Path $kit 'coop-options.ini') "local_fps = 60`r`n"
    Check ((Get-KitLocalFps $kit) -eq 60) 'local_fps = 60'
    Write-File (Join-Path $kit 'coop-options.ini') "local_fps = 144`r`n"
    Check ((Get-KitLocalFps $kit) -eq 0) 'local_fps: anything else is no cap'

    # --- Each game's variables ---
    $env:LICHII_COOP_PAD = 'auto'; $env:LICHII_COOP_COLOR = 'red'; $env:LICHII_COOP_AIM_STICK = 'on,off,off,off'
    $script:KitLocalPlayer1Color = 'red'
    Set-KitLocalEnvironment 1 27561 'pw' 30
    Check ($env:OOT_COOP_LOCAL_HOST -eq '27561:pw' -and $env:LICHII_COOP_PAD -eq '1' -and $env:LICHII_COOP_KEYBOARD -eq 'focus') 'game 1: hosts, pad 1 and the keyboard'
    Check ($env:HOS_FULLSCREEN -eq '0' -and $env:HOS_FPS_MAX -eq '30' -and $env:LICHII_COOP_COLOR -eq 'red' -and -not $env:HOS_WINDOW_NOACTIVATE) 'game 1: a window, the cap, its colour, takes the focus'
    Set-KitLocalEnvironment 1 27561 'pw' 0
    Check (-not $env:HOS_FPS_MAX -and $env:HOS_FULLSCREEN -eq '0') 'game 1 with no local_fps: no cap of ours (the player''s own)'
    Set-KitLocalEnvironment 3 27561 'pw' 30
    Check (-not $env:OOT_COOP_LOCAL_HOST -and -not $env:LICHII_COOP_PAD -and -not $env:LICHII_COOP_KEYBOARD -and -not $env:LICHII_COOP_COLOR) 'game 3: no host, its controller and colour from its coop-player.ini (not player 1''s)'
    Check (-not $env:LICHII_COOP_AIM_STICK) 'game 3: Aim with the left stick from its own coop-player.ini (not the game''s that started it)'
    Check ($env:HOS_WINDOW_NOACTIVATE -eq '1' -and -not $env:HOS_FPS_MAX) 'game 3: opens behind (its cap is in its own options file)'
    # (design-voice-linux P2: voice only in game 1; games 2..N start with LICHII_COOP_VOICE=off, game 1 as found)
    Check ($env:LICHII_COOP_VOICE -eq 'off') 'game 3: voice off for the run (game 1 has the microphone)'
    foreach ($pl in 2, 4) { Set-KitLocalEnvironment $pl 27561 'pw' 0; Check ($env:LICHII_COOP_VOICE -eq 'off') "game ${pl}: voice off for the run" }
    $voiceWas = $script:KitLocalVoiceAtLoad
    $script:KitLocalVoiceAtLoad = $null
    Set-KitLocalEnvironment 1 27561 'pw' 0
    Check (-not $env:LICHII_COOP_VOICE) 'game 1: no voice line of ours (the kit''s coop-options.ini decides)'
    $script:KitLocalVoiceAtLoad = 'ptt'
    Set-KitLocalEnvironment 1 27561 'pw' 0
    Check ($env:LICHII_COOP_VOICE -eq 'ptt') 'game 1: the voice it was started with is kept'
    Set-KitLocalEnvironment 2 27561 'pw' 0
    Check ($env:LICHII_COOP_VOICE -eq 'off') 'game 2: off even when game 1 was started with ptt'
    $script:KitLocalVoiceAtLoad = $voiceWas
    # (design-local-coop-music-0144 P1, patch-v4 0064: music only in game 1; games 2..N start with LICHII_COOP_MUSIC=off)
    $env:LICHII_COOP_MUSIC = 'off'
    Set-KitLocalEnvironment 1 27561 'pw' 0
    Check (-not $env:LICHII_COOP_MUSIC) 'game 1: plays the music (no LICHII_COOP_MUSIC, even one left in the environment)'
    foreach ($pl in 2, 3, 4) { Set-KitLocalEnvironment $pl 27561 'pw' 0; Check ($env:LICHII_COOP_MUSIC -eq 'off') "game ${pl}: music off for the run (sound effects on)" }
    Check (@($script:KitLocalRunKeys) -contains 'LICHII_COOP_MUSIC') 'LICHII_COOP_MUSIC is a run key: put back after the starts, never left for a split-screen game'
    # (design-local-coop-music-0144 P2: coop-options.ini local_music = one (default) or all; anything else is one)
    $musicWas = $script:KitLocalMusic
    Remove-Item (Join-Path $kit 'coop-options.ini') -ErrorAction SilentlyContinue
    Check ((Get-KitLocalMusic $kit) -eq 'one') 'local_music: no file is one (game 1 alone)'
    Write-File (Join-Path $kit 'coop-options.ini') "# local_music = all`r`n"
    Check ((Get-KitLocalMusic $kit) -eq 'one') 'local_music: the shipped commented line is one'
    Write-File (Join-Path $kit 'coop-options.ini') "local_music = all`r`n"
    Check ((Get-KitLocalMusic $kit) -eq 'all') 'local_music = all'
    Write-File (Join-Path $kit 'coop-options.ini') "local_music = ALL   # every game`r`n"
    Check ((Get-KitLocalMusic $kit) -eq 'all') 'local_music = ALL with a comment is all'
    Write-File (Join-Path $kit 'coop-options.ini') "local_music = one`r`n"
    Check ((Get-KitLocalMusic $kit) -eq 'one') 'local_music = one'
    Write-File (Join-Path $kit 'coop-options.ini') "local_music = loud`r`n"
    Check ((Get-KitLocalMusic $kit) -eq 'one') 'local_music: an unknown value is one'
    $script:KitLocalMusic = 'all'
    foreach ($pl in 1, 2, 3, 4) { Set-KitLocalEnvironment $pl 27561 'pw' 0; Check (-not $env:LICHII_COOP_MUSIC) "local_music all: game ${pl} plays the music (no LICHII_COOP_MUSIC)" }
    Check ($env:LICHII_COOP_VOICE -eq 'off') 'local_music all: game 4 still has no voice (game 1''s)'
    $script:KitLocalMusic = 'one'
    Set-KitLocalEnvironment 2 27561 'pw' 0
    Check ($env:LICHII_COOP_MUSIC -eq 'off') 'local_music one: game 2 music off'
    $script:KitLocalMusic = $musicWas
    Remove-Item (Join-Path $kit 'coop-options.ini') -ErrorAction SilentlyContinue
    Set-KitLocalEnvironment 3 27561 'pw' 30
    # (row 301: each game's window shape, Hookshot patch 0047's switches; none given: none set, none left from before)
    Check (-not $env:HOS_ASPECT -and -not $env:HOS_OUTPUT_RES -and -not $env:HOS_WINDOW_SIZE) 'game 3 with no shape: the game''s own picture'
    Set-KitLocalEnvironment 2 27561 'pw' 0 @{ HOS_ASPECT = '1904:2048'; HOS_OUTPUT_RES = '1904x2048'; HOS_WINDOW_SIZE = '1269x1365'; OutputSet = 'system/graphics:output_res=1904x2048' }
    Check ($env:HOS_ASPECT -eq '1904:2048' -and $env:HOS_OUTPUT_RES -eq '1904x2048' -and $env:HOS_WINDOW_SIZE -eq '1269x1365' -and $env:HOS_WINDOW_NOACTIVATE -eq '1') 'game 2: starts with its window''s shape and size'
    # (patch-v4 0029: the v4 game's size is LONGSHOT_SET's output_res, beside the session's own entries; OutputSet is no variable)
    Check ("$env:LONGSHOT_SET" -match '(^|,)system/graphics:output_res=1904x2048(,|$)' -and "$env:LONGSHOT_SET" -match 'skip_title_screen=0' -and -not $env:OutputSet) "v4 0029: game 2's LONGSHOT_SET holds its window's output_res next to the session's entries ($env:LONGSHOT_SET)"
    Set-KitLocalEnvironment 3 27561 'pw' 0
    Check ("$env:LONGSHOT_SET" -notmatch 'output_res') "v4 0029: the next game does not keep the one before's output_res ($env:LONGSHOT_SET)"
    Check (-not $env:HOS_ASPECT -and -not $env:HOS_OUTPUT_RES -and -not $env:HOS_WINDOW_SIZE) 'the next game: the shape of the one before is not kept'
    # (fix-local-controller-fov, row 325 undone: no game of the session gets a Field of view; each keeps its player's own)
    $fovs = @()
    foreach ($pl in 1, 2, 4) { Set-KitLocalEnvironment $pl 27561 'pw' 0; $fovs += "$env:HOS_FOV_DEFAULT" + ($(if ("$env:LONGSHOT_SET" -match 'system/fov') { 'set' } else { '' })) }
    Check (($fovs -join ',') -eq ',,') "fix-local-controller-fov: games 1, 2 and 4 start with no HOS_FOV_DEFAULT and no LONGSHOT_SET Field of view ($($fovs -join ','))"
    foreach ($k in $script:KitLocalRunKeys) { Remove-Item "env:$k" -ErrorAction SilentlyContinue }
    Check (-not $env:HOS_FOV_DEFAULT) 'HOS_FOV_DEFAULT stays put back with the other run variables (a game never inherits one)'
    $lcText = Read-File (Join-Path $scripts 'local-coop.ps1')
    Check (-not ($lcText -match "KitLocalKeys \+ @\('OOT_COOP_LOCAL_HOST'.*\{ \`$saved")) 'the starts put back every variable of KitLocalRunKeys (one list)'
    foreach ($k in 'HOS_ASPECT', 'HOS_OUTPUT_RES', 'HOS_WINDOW_SIZE', 'HOS_FOV_DEFAULT', 'HOS_FULLSCREEN', 'OOT_COOP_LOCAL_HOST') { Check ($script:KitLocalRunKeys -contains $k) "the starts put back $k" }

    # --- Longshot v4 (design-longshot4-ui 0048 + 0028): LONGSHOT_SET's Field of view, Skip title screen off for the run ---
    Check ($script:KitLocalRunKeys -contains 'LONGSHOT_SET') 'v4: the starts put back LONGSHOT_SET'
    Check (-not ($script:KitLocalRunKeys -contains 'HOS_SYSTEM_MODS_OFF')) 'v4 0028: no system mod turned off (Skip opening stays the player''s)'
    Check ((Add-KitEnvEntry '' 'skip-title') -eq 'skip-title') 'v4: a list with one entry'
    Check ((Add-KitEnvEntry 'discord, skip-title' 'skip-title') -eq 'discord,skip-title') 'v4: an entry already there is not doubled, the player''s kept'
    Check ((Add-KitEnvEntry 'system/fov:field_of_view=90,system/cheats:debug_tools=1' 'system/fov:field_of_view=150') -eq 'system/cheats:debug_tools=1,system/fov:field_of_view=150') 'v4: a LONGSHOT_SET entry for the same mod:key is replaced, the others kept'
    $was = $script:KitLocalListsAtLoad
    $script:KitLocalListsAtLoad = @{ LONGSHOT_SET = 'system/cheats:debug_tools=1,system/skip-title:skip_title_screen=1' }
    Set-KitLocalEnvironment 2 27561 'pw' 0
    Check ($env:LONGSHOT_SET -eq 'system/cheats:debug_tools=1,system/skip-title:skip_title_screen=0') "v4 0028: a game of the session starts with Skip title screen off, no Field of view entry, the player's other entries kept ($env:LONGSHOT_SET)"
    Check (-not $env:HOS_SYSTEM_MODS_OFF) 'v4 0028: no system mod turned off'
    $script:KitLocalListsAtLoad = @{ LONGSHOT_SET = $null }
    Set-KitLocalEnvironment 1 27561 'pw' 0 @{}
    Check ($env:LONGSHOT_SET -eq 'system/skip-title:skip_title_screen=0') "v4 0028: no entries of the player's: Skip title screen off alone ($env:LONGSHOT_SET)"
    $script:KitLocalListsAtLoad = $was
    foreach ($k in $script:KitLocalRunKeys) { Remove-Item "env:$k" -ErrorAction SilentlyContinue }
    $playText = Read-File (Join-Path $scripts 'play.ps1')

    # --- The session's port and password ---
    $p = Get-KitLocalPort
    Check ($p -ge 27560 -and $p -lt 27600) "port: a free one from 27560 ($p)"
    $hold = New-Object System.Net.Sockets.UdpClient (New-Object System.Net.IPEndPoint ([System.Net.IPAddress]::Loopback, $p))
    try { Check ((Get-KitLocalPort) -ne $p) 'port: one held is skipped' } finally { $hold.Close() }
    $pw = New-KitLocalPassword
    Check ($pw -match '^[0-9a-f]{24}$' -and $pw -ne (New-KitLocalPassword)) 'password: random, 24 letters'

    # --- The windows ---
    $two = Get-KitLocalRects @(0, 0, 1920, 1040) 2
    Check ($two.Count -eq 2 -and $two[0][0] -eq 0 -and $two[1][0] -eq 960 -and $two[0][2] -eq 960 -and $two[0][1] -eq $two[1][1]) "2 games side by side ($(($two | ForEach-Object { $_ -join ',' }) -join ' / '))"
    Check ($two[0][1] -eq 0 -and $two[0][3] -eq 1040 -and $two[1][3] -eq 1040) 'row 301: 2 games each fill their half, the whole height (no 16:9 band in the middle)'
    # (the owner's 4K screen at 150 %: the work area in physical pixels, 3840 x 2100 with a 60-pixel taskbar)
    $k4 = Get-KitLocalRects @(0, 0, 3840, 2100) 2
    Check ($k4[0][2] -eq 1920 -and $k4[0][3] -eq 2100 -and $k4[1][0] -eq 1920) "row 301: 4K, 2 games: two 1920 x 2100 halves ($(($k4 | ForEach-Object { $_ -join ',' }) -join ' / '))"
    Initialize-KitLocalWin32
    $f144 = [KitLocalWin32]::Frame(144)   # (WS_OVERLAPPEDWINDOW's frame at 144 dpi, from Windows: AdjustWindowRectExForDpi)
    $fw = $f144[2] - $f144[0]; $fh = $f144[3] - $f144[1]
    $c4 = Get-KitLocalClient $k4[0] $f144
    Check ($c4[0] -eq 1920 - $fw -and $c4[1] -eq 2100 - $fh) "row 301: the half's picture area is the window less its frame ($($c4 -join 'x'), frame $($f144 -join ','))"
    $sh = Get-KitLocalShapeEnv $c4 144
    Check ($sh.OutputSet -eq "system/graphics:output_res=$($sh.HOS_OUTPUT_RES)") "v4 0029: the same size as LONGSHOT_SET's output_res ($($sh.OutputSet))"
    $ew = [int]([math]::Floor($c4[0] / 8) * 8); $eh = [int]([math]::Floor($c4[1] / 8) * 8)
    Check ($sh.HOS_ASPECT -eq "$($c4[0]):$($c4[1])" -and $sh.HOS_OUTPUT_RES -eq "${ew}x${eh}" -and $sh.HOS_WINDOW_SIZE -eq "$([int][math]::Round($c4[0] * 96 / 144))x$([int][math]::Round($c4[1] * 96 / 144))") "row 301: game switches for that half: shape, size (8-pixel steps), the window at 96 dpi ($($sh.HOS_ASPECT) $($sh.HOS_OUTPUT_RES) $($sh.HOS_WINDOW_SIZE))"
    Check ($c4[0] / $c4[1] -lt 1.0 -and $c4[0] / $c4[1] -gt 0.85) "row 301: a 4K half is about 8:9, narrower than 5:4 (Hookshot patch 0047 takes it: $([math]::Round($c4[0] / $c4[1], 4)))"
    # Row 451 (the owner's 4K at 150 %, output_res 1920x1080): the picture in physical pixels, never the own HEIGHT kept
    # (it was 1008x1080 in a 1898 x 2032 half, stretched 1.9x); the owner's own half: 1896x2032.
    $own = Get-KitLocalShapeEnv @(1898, 2032) 144 @(1920, 1080)
    Check ($own.HOS_OUTPUT_RES -eq '1896x2032' -and $own.HOS_ASPECT -eq '1898:2032' -and $own.HOS_WINDOW_SIZE -eq '1265x1355') "row 451: 4K at 150 %, output_res 1920x1080: the half's own physical pixels ($($own.HOS_OUTPUT_RES) $($own.HOS_WINDOW_SIZE))"
    $own = Get-KitLocalShapeEnv $c4 144 @(1920, 1080)
    Check ($own.HOS_OUTPUT_RES -eq $sh.HOS_OUTPUT_RES) "row 451: 4K half, output_res 1920x1080 as no output_res: full size ($($own.HOS_OUTPUT_RES))"
    $own = Get-KitLocalShapeEnv $c4 144 @(3840, 2160)
    Check ($own.HOS_OUTPUT_RES -eq $sh.HOS_OUTPUT_RES) "row 451: 4K half, output_res 3840x2160: full size, never above the window ($($own.HOS_OUTPUT_RES))"
    # (1080p screen at 100 %: a 952 x 1009 half; 1440p at 100 %: 1272 x 1369; output_res at the screen: full size)
    $p1 = Get-KitLocalShapeEnv @(952, 1009) 96 @(1920, 1080)
    Check ($p1.HOS_OUTPUT_RES -eq '952x1008' -and $p1.HOS_WINDOW_SIZE -eq '952x1009') "row 451: 1080p half at output_res 1920x1080: its own pixels ($($p1.HOS_OUTPUT_RES))"
    $p2 = Get-KitLocalShapeEnv @(1272, 1369) 96 @(2560, 1440)
    Check ($p2.HOS_OUTPUT_RES -eq '1272x1368') "row 451: 1440p half at output_res 2560x1440: its own pixels ($($p2.HOS_OUTPUT_RES))"
    # (a player who lowered output_res keeps that density: 1280x720 in a 1440p half whose 16:9 band was 1272 wide: full;
    # 1280x720 in the 4K half (band 1898 wide): 1280/1898 each way; 640x360 in a 1080p half: 640/952 each way)
    $l1 = Get-KitLocalShapeEnv @(1272, 1369) 96 @(1280, 720)
    Check ($l1.HOS_OUTPUT_RES -eq '1272x1368') "row 451: 1440p half, output_res 1280x720 (band 1272): full ($($l1.HOS_OUTPUT_RES))"
    $l2 = Get-KitLocalShapeEnv @(1898, 2032) 144 @(1280, 720)
    $lw, $lh = $l2.HOS_OUTPUT_RES -split 'x'
    Check ([int]$lw -eq 1280 -and [math]::Abs([int]$lh - 2032 * 1280 / 1898) -le 8) "row 451: 4K half, output_res 1280x720: the density it had (1280 of a 1898 band, $($l2.HOS_OUTPUT_RES))"
    $l3 = Get-KitLocalShapeEnv @(952, 1009) 96 @(640, 360)
    $lw, $lh = $l3.HOS_OUTPUT_RES -split 'x'
    Check ([int]$lw -eq 640 -and [math]::Abs([int]$lh - 1009 * 640 / 952) -le 8) "row 451: 1080p half, output_res 640x360: lowered as before ($($l3.HOS_OUTPUT_RES))"
    # (a quarter of a 1080p screen, wider than 16:9 is not: 952 x 480: the band is its height's 16:9, 853; 1280x720 >= it: full)
    $l4 = Get-KitLocalShapeEnv @(952, 480) 96 @(1280, 720)
    Check ($l4.HOS_OUTPUT_RES -eq '952x480') "row 451: a wide quarter: full ($($l4.HOS_OUTPUT_RES))"
    $big = Get-KitLocalShapeEnv @(3824, 4200) 96
    $bw, $bh = $big.HOS_OUTPUT_RES -split 'x'
    Check ([int]$bw * [int]$bh -le 5120 * 2880 -and [math]::Abs([int]$bw / [int]$bh - 3824 / 4200) -lt 0.01) "row 301: a half of an 8K screen: at most 5120 x 2880's pixels, its shape kept ($($big.HOS_OUTPUT_RES))"
    Check ((Get-KitLocalClient @(0, 0, 300, 300) $f144)[0] -eq 0 -and (Get-KitLocalShapeEnv @(0, 0) 96).Count -eq 0) 'row 301: a window too small: no switches (the game''s own picture)'
    $qc = Get-KitLocalClient (Get-KitLocalRects @(0, 0, 3840, 2100) 4)[3] $f144
    $q = Get-KitLocalShapeEnv $qc 144
    Check ($qc[0] -eq 1920 - $fw -and $qc[1] -eq 1050 - $fh -and $q.HOS_ASPECT -eq "$($qc[0]):$($qc[1])") "row 301: 4K, a quarter: its own shape ($($q.HOS_ASPECT))"
    Write-File (Join-Path $root 'opts\longshot_options.ini') "output_res=1920x1080`r`nfullscreen=0`r`n"
    Check ((Get-KitLocalOutputHeight (Join-Path $root 'opts')) -eq 1080 -and ((Get-KitLocalOutputSize (Join-Path $root 'opts')) -join 'x') -eq '1920x1080') 'row 301/451: the player''s own output_res is read'
    Write-File (Join-Path $root 'opts\longshot_options.ini') "output_res=2`r`n"
    Check ((Get-KitLocalOutputHeight (Join-Path $root 'opts')) -eq 2160 -and ((Get-KitLocalOutputSize (Join-Path $root 'opts')) -join 'x') -eq '3840x2160') 'row 301/451: an output_res number saved before (2: 3840 x 2160)'
    Check ((Get-KitLocalOutputHeight (Join-Path $root 'none')) -eq 0 -and ((Get-KitLocalOutputSize (Join-Path $root 'none')) -join 'x') -eq '0x0') 'row 301/451: no options file: the game''s own'
    Initialize-KitLocalWin32
    $dpi = [KitLocalWin32]::Dpi(); $fr = [KitLocalWin32]::Frame($dpi); $wa = [KitLocalWin32]::WorkArea()
    Check ($dpi -ge 96 -and $fr[0] -lt 0 -and $fr[1] -lt $fr[0] -and $fr[2] -gt 0) "row 301: this PC's DPI ($dpi) and the window frame there ($($fr -join ','))"
    Check ($wa[2] -gt $wa[0] -and $wa[3] -gt $wa[1]) "row 301: the work area in physical pixels ($($wa -join ','))"
    $f96 = [KitLocalWin32]::Frame(96); $f2 = [KitLocalWin32]::Frame(192)
    Check (($f2[2] - $f2[0]) -gt ($f96[2] - $f96[0]) -and ($f2[3] - $f2[1]) -gt ($f96[3] - $f96[1])) "row 301: the frame grows with the DPI ($($f96 -join ',') at 96, $($f2 -join ',') at 192)"
    $four = Get-KitLocalRects @(-1920, 100, 0, 1180) 4
    Check ($four.Count -eq 4 -and $four[3][0] -eq -960 -and $four[3][1] -eq 640 -and $four[0][3] -eq 540) "4 games in quarters, on a monitor left of the primary ($(($four | ForEach-Object { $_ -join ',' }) -join ' / '))"
    $three = Get-KitLocalRects @(0, 0, 1920, 1040) 3
    Check ($three.Count -eq 3 -and $three[2][0] -eq 0 -and $three[2][1] -eq 520) '3 games: quarters, the 4th empty'
    foreach ($r in @($two + $four + $three)) { if ($r[2] -le 0 -or $r[3] -le 0) { Check $false "a window with no size: $($r -join ',')" } }
    # --- Layouts (design-local-coop-layouts phase 1): Get-KitLocalPlan over made-up monitor lists ---
    function New-FakeMonitor([int]$I, [int]$X, [int]$Y, [int]$W, [int]$H, [int]$Dpi = 96, [bool]$Primary = $false, [int]$Bar = 0) {
        @{ Index = $I; Name = "\\.\DISPLAY$I"; Rect = @($X, $Y, ($X + $W), ($Y + $H)); Work = @($X, $Y, ($X + $W), ($Y + $H - $Bar)); Dpi = $Dpi; Primary = $Primary }
    }
    $m1080 = @(New-FakeMonitor 1 0 0 1920 1080 96 $true 40)
    $pl = Get-KitLocalPlan $m1080 2 @{}
    $old2 = Get-KitLocalRects @(0, 0, 1920, 1040) 2
    Check ($pl.Layout -eq 'tile' -and -not $pl.Problems -and -not $pl.Notes -and ($pl.Slots[0].Rect -join ',') -eq ($old2[0] -join ',') -and ($pl.Slots[1].Rect -join ',') -eq ($old2[1] -join ',') -and -not $pl.Slots[0].Full) "layouts: no key = as before (2 halves of the primary's work area) ($(($pl.Slots | ForEach-Object { $_.Rect -join ',' }) -join ' / '))"
    $pl = Get-KitLocalPlan $m1080 2 @{ Layout = 'monitors' }
    Check ($pl.Problems.Count -eq 1 -and $pl.Problems[0] -match '1 monitor for 2 players: players 1 and 2 share monitor 1' -and -not $pl.Slots[0].Full -and $pl.Slots[1].Rect[0] -eq 960) "layouts: own monitor each on 1 monitor: shared side by side, said as a Problem ($($pl.Problems -join ' | '))"
    $pl = Get-KitLocalPlan $m1080 2 @{ Layout = 'auto' }
    Check (-not $pl.Problems -and ($pl.Notes -join ' ') -match 'share monitor 1') 'layouts: auto on 1 monitor shares it, a Note (not a Problem)'
    $mixed = @((New-FakeMonitor 1 0 0 1920 1080 96 $true 40), (New-FakeMonitor 2 1920 0 3840 2160 144))
    $pl = Get-KitLocalPlan $mixed 2 @{ Layout = 'monitors' }
    Check (-not $pl.Problems -and $pl.Slots[0].Full -and $pl.Slots[1].Full -and $pl.Slots[0].Monitor -eq 1 -and $pl.Slots[1].Monitor -eq 2 -and $pl.Slots[1].Dpi -eq 144 -and ($pl.Slots[1].Rect -join ',') -eq '1920,0,3840,2160' -and ($pl.Slots[0].Rect -join ',') -eq '0,0,1920,1040') "layouts: 2 monitors (100 % + 150 %): a game full screen on each, placed on its work area first ($(($pl.Slots | ForEach-Object { $_.Rect -join ',' }) -join ' / '))"
    $lay = Get-KitLocalLayout 2 -Monitors $mixed
    Check ($lay.Rects.Count -eq 2) 'layouts: no kit: as before'
    $choiceKit = Join-Path $root 'layout-kit'; New-Item -ItemType Directory -Force -Path $choiceKit | Out-Null
    Write-File (Join-Path $choiceKit 'coop-options.ini') "# local_layout = side`r`nlocal_layout = Monitors`r`nlocal_monitors = \\.\DISPLAY2, 1  # mine`r`nlocal_fit = 16:9`r`n"
    $ch = Get-KitLocalChoice $choiceKit
    Check ($ch.Layout -eq 'monitors' -and $ch.Fit -eq '16:9' -and $ch.Monitors.Count -eq 2 -and $ch.Monitors[0] -eq '\\.\DISPLAY2' -and $ch.Monitors[1] -eq '1' -and $ch.Share -eq '') "layouts: coop-options.ini keys read (lower case, a list, comments off) ($($ch.Layout); $($ch.Monitors -join '|'))"
    $pl = Get-KitLocalPlan $mixed 2 $ch
    Check ($pl.Slots[0].Monitor -eq 2 -and $pl.Slots[1].Monitor -eq 1 -and $pl.Fit -eq '16:9') 'layouts: local_monitors by device name, then by number'
    $lay = Get-KitLocalLayout 2 -Kit $choiceKit -Monitors $mixed
    Check ($lay.Full[0] -and $lay.Full[1] -and $lay.Dpis[0] -eq 144 -and $lay.Clients[0][0] -eq 0 -and @((Get-KitLocalPlayerShape $lay 1 $root).Keys | Where-Object { $_ -ne 'HOS_COOP_WINDOW_RECT' }).Count -eq 0 -and (Get-KitLocalPlayerShape $lay 1 $root)['HOS_COOP_WINDOW_RECT'] -eq (@($lay.Rects[0]) -join ',')) 'layouts: picture 16:9: no shape switches, the window''s place only (patch-v4 0032)'
    Check ((Read-File (Join-Path $choiceKit 'logs\local-coop.log')) -match 'Local co-op layout: monitors, picture 16:9, 2 monitor' -and (Read-File (Join-Path $choiceKit 'logs\local-coop.log')) -match 'player 1: monitor 2 \(3840x2160, Windows: 2\), full screen') 'layouts: the plan is logged in logs\local-coop.log'
    Write-File (Join-Path $choiceKit 'coop-options.ini') "local_layout = monitors`r`n"
    $lay = Get-KitLocalLayout 2 -Kit $choiceKit -Monitors $mixed
    $sh2 = Get-KitLocalPlayerShape $lay 2 $root
    Check ($sh2.HOS_ASPECT -eq '3840:2160' -and $sh2.HOS_WINDOW_SIZE -eq "$([int][math]::Round((3840 - ($lay.Frames[1][2] - $lay.Frames[1][0])) * 96 / 144))x$([int][math]::Round((2160 - ($lay.Frames[1][3] - $lay.Frames[1][1])) * 96 / 144))") "layouts: a full-screen slot's picture is its monitor's shape, its window its work area at that monitor's DPI ($($sh2.HOS_ASPECT), $($sh2.HOS_WINDOW_SIZE))"
    $sh1 = Get-KitLocalPlayerShape $lay 1 $root
    Check ($sh1.HOS_ASPECT -eq '1920:1080') "layouts: player 1 fills the 1080p monitor ($($sh1.HOS_ASPECT))"
    $three = @((New-FakeMonitor 1 0 0 1920 1080 96 $true), (New-FakeMonitor 2 1920 0 1920 1080), (New-FakeMonitor 3 3840 0 2560 1440 120))
    $pl = Get-KitLocalPlan $three 4 @{ Layout = 'monitors' }
    Check ($pl.Slots[0].Monitor -eq 1 -and $pl.Slots[3].Monitor -eq 1 -and -not $pl.Slots[0].Full -and $pl.Slots[1].Full -and $pl.Slots[2].Full -and $pl.Slots[3].Rect[0] -eq 960 -and ($pl.Problems -join ' ') -match '3 monitors for 4 players: players 1 and 4 share monitor 1 \(1920x1080, Windows: 1\) side by side') "layouts: 3 monitors, 4 players: players 1 and 4 share monitor 1, said before ($($pl.Problems -join ' | '))"
    $pl = Get-KitLocalPlan $three 4 @{ Layout = 'monitors'; Share = 'stacked' }
    Check ($pl.Slots[3].Rect[1] -eq 540 -and $pl.Slots[3].Rect[0] -eq 0) 'layouts: local_share = stacked: the shared monitor top and bottom'
    $portrait = @((New-FakeMonitor 1 0 0 1920 1080 96 $true), (New-FakeMonitor 2 1920 -420 1080 1920))
    $pl = Get-KitLocalPlan $portrait 2 @{ Layout = 'stacked'; Monitors = @('2') }
    Check (-not $pl.Notes -and $pl.Slots[0].Rect[1] -eq -420 -and $pl.Slots[1].Rect[1] -eq 540 -and $pl.Slots[0].Rect[2] -eq 1080 -and $pl.Slots[1].Monitor -eq 2) "layouts: a portrait monitor (player 1's), top and bottom ($(($pl.Slots | ForEach-Object { $_.Rect -join ',' }) -join ' / '))"
    $pl = Get-KitLocalPlan $portrait 2 @{ Layout = 'monitors' }
    Check ($pl.Slots[1].Full -and $pl.Slots[1].Screen[2] -eq 1080 -and $pl.Slots[1].Screen[3] -eq 1920) 'layouts: full screen on a portrait monitor keeps its shape'
    $pl = Get-KitLocalPlan $mixed 2 @{ Layout = 'monitors'; Monitors = @('\\.\DISPLAY9', '2') }
    Check ($pl.Problems.Count -eq 1 -and $pl.Problems[0] -match 'DISPLAY9' -and $pl.Problems[0] -match 'not connected' -and $pl.Slots[1].Monitor -eq 2) "layouts: a monitor that is gone is a Problem; the player gets another ($($pl.Problems -join ' | '))"
    $pl = Get-KitLocalPlan $m1080 3 @{ Layout = 'stacked' }
    Check ($pl.Slots[2].Rect[1] -eq 520 -and $pl.Slots[1].Rect[0] -eq 960 -and ($pl.Notes -join ' ') -match 'too thin or too wide; they go in quarters') "layouts: 3 stacked on 1040 px would be 346 px each: quarters, said ($($pl.Notes -join ' | '))"
    $pl = Get-KitLocalPlan $m1080 2 @{ Layout = 'stacked' }
    Check ($pl.Slots[1].Rect[1] -eq 520 -and $pl.Slots[1].Rect[2] -eq 1920 -and -not $pl.Notes) 'layouts: 2 stacked: two full-width rows'
    $pl = Get-KitLocalPlan $m1080 4 @{ Layout = 'side' }
    Check ($pl.Slots[3].Rect[0] -eq 960 -and $pl.Slots[3].Rect[1] -eq 520) 'layouts: side by side with 4 players is 2x2'
    $pl = Get-KitLocalPlan $m1080 3 @{ Layout = 'side' }
    Check ($pl.Slots[2].Rect[0] -eq 1280 -and $pl.Slots[2].Rect[2] -eq 640 -and $pl.Slots[2].Rect[3] -eq 1040) 'layouts: 3 side by side: three columns, whole height'
    $pl = Get-KitLocalPlan $m1080 2 @{ Layout = 'quarters' }
    Check ($pl.Slots[1].Rect[0] -eq 960 -and $pl.Slots[1].Rect[3] -eq 520) 'layouts: quarters with 2 players: the top two quarters'
    $lay = Get-KitLocalLayout 2 -Monitors $m1080
    $pl = Get-KitLocalPlan $m1080 2 @{ Layout = 'free' }
    Check ($null -eq $pl.Slots[0].Rect -and $null -eq $pl.Slots[1].Rect -and ($pl.Notes -join ' ') -match 'F11') 'layouts: free: no place, F11 said'
    Write-File (Join-Path $choiceKit 'coop-options.ini') "local_layout = free`r`n"
    $lay = Get-KitLocalLayout 2 -Kit $choiceKit -Monitors $m1080
    Check ($null -eq $lay.Rects[1] -and (Get-KitLocalPlayerShape $lay 2 $root).Count -eq 0) 'layouts: free: no shape switches'
    $pl = Get-KitLocalPlan $m1080 2 @{ Layout = 'grid' }
    Check ($pl.Layout -eq 'tile' -and ($pl.Notes -join ' ') -match 'grid is not a layout') 'layouts: an unknown layout is as before, said'
    $mons = Get-KitLocalMonitors
    Check ($mons.Count -ge 1 -and $mons[0].Index -eq 1 -and $mons[0].Dpi -ge 96 -and @($mons | Where-Object { $_.Primary }).Count -eq 1) "layouts: this PC's monitors ($(($mons | ForEach-Object { Get-KitLocalMonitorLabel $_ }) -join ', '))"
    $w = Get-KitLocalLayout 2 @(0, 0, 1920, 1040)
    Check (($w.Rects[1] -join ',') -eq '960,0,960,1040' -and -not $w.Full[0] -and $w.Clients[0][0] -gt 0) 'layouts: -Work (the in-game test) is tiled as before'
    Check ((Get-KitV4LocalSet 1 0 -Full) -contains 'system/graphics:fullscreen_mode=1' -and -not ((Get-KitV4LocalSet 2 0) -match 'fullscreen_mode') -and (Get-KitV4LocalSet 1 0 -Full) -contains 'system/graphics:fullscreen=0') 'layouts: v4 full-screen slot runs Borderless and still starts windowed'
    $lcText = Read-File (Join-Path $scripts 'local-coop.ps1')
    Check ($lcText.Contains("@('fullscreen_monitor_id', '')") -and ([regex]::Matches($lcText, 'Get-KitLocalLayout \$(Players|parts) -Kit \$Kit')).Count -eq 3) 'layouts: games 2..N full screen where their window is; every start reads the plan (the 0.13 start went with I6)'
    Check ((Read-File (Join-Path $release 'kit\coop-options.ini')) -match '(?m)^#\s*local_layout = monitors') 'coop-options.ini explains local_layout'
    # Review round 2: every start places through Set-KitLocalSlotWindow (v3 page games 2..N: full screen, free = no place);
    # the one Place call is inside Set-KitLocalWindowPlace (placed again when a DPI change moved the window).
    Check (([regex]::Matches($lcText, 'Set-KitLocalWindowPlace \$h ')).Count -eq 0 -and ([regex]::Matches($lcText, '\[KitLocalWin32\]::Place\(')).Count -eq 2 -and ([regex]::Matches($lcText, 'Set-KitLocalSlotWindow \$h \$rects\[\$who\[\$i\] - 1\] \$who\[\$i\] \$layout')).Count -eq 1) 'layouts: all starts place through Set-KitLocalSlotWindow; one placer'
    Check ((Test-KitLocalRectIs @(100, 0, 1060, 1040) @(100, 0, 960, 1040)) -and -not (Test-KitLocalRectIs @(100, 0, 1540, 1560) @(100, 0, 960, 1040)) -and (Test-KitLocalRectIs $null @(0, 0, 1, 1))) 'layouts: a window moved by a DPI change is seen (placed again)'
    Check ($lcText -match "placed again \(monitor scale\)") 'layouts: the place line says placed again'


    # The Local co-op page's Start / Place the windows: every running game goes where the plan says.
    Check ((Get-KitLocalWindowMove $true $true $false $true) -eq 'keep' -and (Get-KitLocalWindowMove $false $false $true $true) -eq 'place' -and
        (Get-KitLocalWindowMove $false $true $true $true) -eq 'keep' -and (Get-KitLocalWindowMove $false $true $false $true) -eq 'leave' -and
        (Get-KitLocalWindowMove $false $true $true $false) -eq 'leave') 'running windows: free and right full screen are kept, wrong full screen leaves it first'
    & {
        # (made-up running games 2 to 4: player 3 is full screen where the plan wants a window; nothing is started)
        $script:moved = @(); $script:left = @()
        function Get-KitLocalRunningIds([string]$Game) { return @{ 2 = 22; 3 = 33; 4 = 44 } }
        function Get-KitLocalWindowOf([int]$ProcessId) { return [IntPtr]$ProcessId }
        function Get-KitLocalWindowState([IntPtr]$Handle) { return @{ Full = ($Handle -eq [IntPtr]33); Monitor = @(0, 0, 1920, 1080) } }
        function Exit-KitLocalFullScreen([IntPtr]$Handle, [int]$Seconds = 5) { $script:left += [int]$Handle; return $true }
        function Set-KitLocalSlotWindow([IntPtr]$Handle, [int[]]$Rect, [int]$Player, [hashtable]$Layout) { $script:moved += "$Player=$([int]$Handle)" }
        $r = Join-Path $root 'place-result.txt'
        $ini = Join-Path $kit 'coop-options.ini'
        $had = if (Test-Path -LiteralPath $ini) { [System.IO.File]::ReadAllText($ini) } else { $null }
        [System.IO.File]::WriteAllText($ini, "local_layout = tile`n")
        $games = @(Add-KitLocalCoop $kit (Join-Path $game 'longshot.exe') 2 27561 'pw-from-game' 11 $r 6>$null)
        Check ($games.Count -eq 0 -and ($script:moved -join ' ') -eq '1=11 2=22 3=33 4=44') "running windows: game 1 and every running game are placed ($($script:moved -join ' '))"
        Check (($script:left -join ',') -eq '33') 'running windows: only the full-screen one leaves full screen'
        # (nothing saved: the full-screen game stays as it is, the others are placed)
        [System.IO.File]::WriteAllText($ini, '')
        $script:moved = @(); $script:left = @()
        $null = Add-KitLocalCoop $kit (Join-Path $game 'longshot.exe') 2 27561 'pw-from-game' 11 $r 6>$null
        Check (-not $script:left -and ($script:moved -join ' ') -eq '1=11 2=22 4=44') "running windows: nothing saved, a full-screen game stays as it is ($($script:moved -join ' '))"
        if ($null -eq $had) { Remove-Item -LiteralPath $ini } else { [System.IO.File]::WriteAllText($ini, $had) }
    }

    # --- The start, the kit and collect-logs use it ---
    $play = Read-File (Join-Path $scripts 'play.ps1')
    Check ($play -match '-AskLocal:\(-not \$env:OOT_COOP_TEST_KIT -and \$RestartOf -le 0\)') 'play.ps1: Squadala''s start asks about local co-op only at the kit''s own start, never in the autotest''s kit mode or a restart'
    Check ((Read-File (Join-Path $release 'make_kit_hookshot.ps1')).Contains("'local-coop.ps1'")) 'the kit ships local-coop.ps1'

    # From the game (local-coop-start.ps1, the Local co-op page's Start): game 1 hosts already; the missing players'
    # games are made and started into its session. This made-up longshot.exe does not start, so each is a game that
    # did not start (the page's "Did not start: player 2 and 3."), and nothing is left half done.
    Check ((Read-File (Join-Path $release 'make_kit_hookshot.ps1')).Contains("'local-coop-start.ps1'")) 'the kit ships local-coop-start.ps1'
    Check (@(Get-KitLocalRunning $game).Count -eq 0) 'from the game: no extra game runs in the made-up folder'
    $result = Join-Path $game 'local-players\start-result.txt'
    $env:LICHII_COOP_PAD = '1'   # (game 1's, inherited by the launcher: never player 2's)
    $null = @(Add-KitLocalCoop $kit (Join-Path $game 'longshot.exe') 3 27561 'pw-from-game' 0 $result 6>$null)
    $said = Read-File $result
    Check ($said -match '(?m)^started=\r?$') "from the game: nothing started ($said)"
    Check ($said -match '(?m)^failed=2,3\r?$') 'from the game: players 2 and 3 did not start (the result says so)'
    Check ($said -match '(?m)^problem=Player 2') 'from the game: the problem line names the first game that did not start'
    $p3 = Read-File (Join-Path $game 'local-players\player3\coop.ini')
    Check ($p3 -match '(?m)^server = 127\.0\.0\.1' -and $p3 -match '(?m)^port = 27561' -and $p3 -match '(?m)^password = pw-from-game') 'from the game: player 3 gets game 1''s session'
    Check ((Read-File (Join-Path $game 'local-players\player3\coop-player.ini')) -match '(?m)^LICHII_COOP_PAD\s*=\s*3') 'from the game: player 3 reads controller 3'
    Check ("$env:LICHII_COOP_PAD" -eq '1') 'from the game: the launcher''s own variables are put back'
    Check ((Read-File (Join-Path $game 'local-players\instances.txt')) -match '(?m)^3=') 'from the game: instances.txt lists the session''s games for collect-logs'
    $null = @(Add-KitLocalCoop $kit (Join-Path $game 'longshot.exe') 9 27561 'pw-from-game' 0 $result 6>$null)
    Check ((Read-File $result) -match '(?m)^failed=2,3,4\r?$') 'from the game: more than 4 asked = 4 games (the most)'
    $start = Read-File (Join-Path $scripts 'local-coop-start.ps1')
    Check ($start.Contains('Add-KitLocalCoop') -and $start.Contains('problem-send.ps1')) 'local-coop-start.ps1 runs Add-KitLocalCoop and watches each game for problem reports'
    Remove-Item -Path env:LICHII_COOP_PAD -ErrorAction SilentlyContinue
    Initialize-KitLocalWin32
    Check (-not [KitLocalWin32]::FillsScreen([IntPtr]::Zero)) 'from the game: no window is not a full-screen one (game 1''s window is placed only when not full screen)'
    # fix-local-fullscreen-0143: the game's full screen is shown = no caption OR the property "Longshot.FramedFullscreen"
    # (Longshot v4.1 framed full screen keeps the caption bits). Real windows made here (never shown), test-only SetProp.
    Add-Type -AssemblyName System.Windows.Forms
    if (-not ('KitLocalTestProp' -as [type])) {
        Add-Type -Name KitLocalTestProp -Namespace '' -MemberDefinition @'
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern bool SetProp(IntPtr h, string name, IntPtr data);
[DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr RemoveProp(IntPtr h, string name);
'@
    }
    $fsCap = New-Object System.Windows.Forms.Form
    $fsBare = New-Object System.Windows.Forms.Form; $fsBare.FormBorderStyle = 'None'
    try {
        $hc = $fsCap.Handle; $hb = $fsBare.Handle
        Check (-not [KitLocalWin32]::FullScreenShown($hc)) 'full screen shown: a window with a caption and no framed property is not full screen'
        [void][KitLocalTestProp]::SetProp($hc, 'Longshot.FramedFullscreen', [IntPtr]1)
        Check ([KitLocalWin32]::FullScreenShown($hc)) 'full screen shown: caption + "Longshot.FramedFullscreen" (framed full screen) is full screen'
        [void][KitLocalTestProp]::RemoveProp($hc, 'Longshot.FramedFullscreen')
        Check (-not [KitLocalWin32]::FullScreenShown($hc)) 'full screen shown: the property removed (the game left full screen) is not full screen'
        Check ([KitLocalWin32]::FullScreenShown($hb)) 'full screen shown: no caption (plain full screen) is full screen'
        Check (-not [KitLocalWin32]::FullScreenShown([IntPtr]::Zero)) 'full screen shown: no window is not full screen'
    } finally { $fsCap.Dispose(); $fsBare.Dispose() }
    $lcFs = Read-File (Join-Path $scripts 'local-coop.ps1')
    Check ($lcFs.Contains('"Longshot.FramedFullscreen"') -and -not $lcFs.Contains('Captionless')) 'local-coop.ps1 reads full screen with the framed property and has no caption-only check (Captionless)'
    Check ((Read-File (Join-Path $scripts 'collect-logs.ps1')).Contains("local-players")) 'collect-logs takes the local players'' logs'
    Check ((Read-File (Join-Path $release 'kit\coop-options.ini')) -match '(?m)^#\s*local_fps') 'coop-options.ini explains local_fps'
    # Row 446: Start from a game 1 started alone restarts it with its part's shape (Restart-KitLocalHost), into the same
    # session; it is never lost: a close not taken or a game not found keeps it running as it is.
    $sleeper = Start-Process -FilePath 'powershell.exe' -ArgumentList '-NoProfile', '-Command', 'Start-Sleep 120' -WindowStyle Hidden -PassThru
    $sleeperExe = (Get-Command powershell.exe).Source
    $lay = Get-KitLocalLayout 2 @(0, 0, 1920, 1040)
    $kill = { param($p) $p.Kill(); $true }
    $env:HOS_RESTART_OF = '4242'; $env:LICHII_COOP_COLOR = 'blue'; Remove-Item -Path env:OOT_COOP_LOCAL_HOST -ErrorAction SilentlyContinue
    $global:r446 = $null
    $r = Restart-KitLocalHost $sleeperExe $sleeper.Id 27561 'pw446' 0 $lay -CloseSeconds 10 -Close { param($p) $false } -Launch { $global:r446 = 'called'; [pscustomobject]@{ HasExited = $true; Id = 0 } }
    Check ($r.State -eq 'kept' -and -not $sleeper.HasExited -and $null -eq $global:r446) "row 446: the close not taken: game 1 keeps running, nothing started ($($r.Why))"
    Check ($r.Why -match 'did not take the close \(the close said no\)') "row 1507: the kept line says which case ($($r.Why))"
    # Row 1507: the close goes to the game's own window (class Longshot / Hookshot), not .NET's first window of the process
    $wins = @('11|#32770|1|0|0', '12|Longshot|1|0|1', '13|Longshot|0|0|0')
    $q = Request-KitLocalGameClose $sleeper -List { param($id) $wins } -Post { param($w) $global:posted1507 = $w.Handle; 0 }
    Check ($q.Asked -and $global:posted1507 -eq 12 -and -not $sleeper.HasExited) "row 1507: a box in front and the game window disabled: WM_CLOSE to the visible game window (posted to $global:posted1507)"
    Check ((Select-KitLocalCloseWindow @('21|Longshot|0|0|0', '22|Hookshot|1|1|0')).Handle -eq 22 -and (Select-KitLocalCloseWindow @('23|Longshot|0|0|0')).Handle -eq 23) 'row 1507: a visible game window first, a hidden one only when none is visible'
    Check ($null -eq (Select-KitLocalCloseWindow @('24|#32770|1|0|0', '25|longshot|1|0|0', 'bad')) -and $null -eq (Select-KitLocalCloseWindow @())) 'row 1507: no game window (class exact): none picked'
    $q = Request-KitLocalGameClose $sleeper -List { param($id) @('31|Longshot|1|0|0') } -Post { param($w) 5 }
    Check (-not $q.Asked -and $q.Why -match 'its window \(Longshot\) refused the close \(Windows error 5\)') "row 1507: the post refused: not asked, said ($($q.Why))"
    $q = Request-KitLocalGameClose $sleeper -List { param($id) @() } -Post { param($w) $global:posted1507 = 'wrong'; 0 }
    Check (-not $q.Asked -and $q.Why -match '^no window of its process \d+ was found$' -and $global:posted1507 -ne 'wrong' -and -not $sleeper.HasExited) "row 1507: no window: CloseMainWindow says no, not asked ($($q.Why))"
    $q = Request-KitLocalGameClose $sleeper -List { param($id) @('41|#32770|1|0|0', '42|IME|0|0|0') }
    Check (-not $q.Asked -and $q.Why -match 'none of its 2 windows is the game''s \(visible: 1\)') "row 1507: only other windows: said with the count ($($q.Why))"
    $realWins = $null; try { Initialize-KitLocalWin32; $realWins = [KitLocalWin32]::WindowsOf([uint32]$sleeper.Id) } catch { $realWins = "$_" }
    Check ($realWins -is [string[]]) "row 1507: KitLocalWin32.WindowsOf compiles and lists a process's windows ($(@($realWins).Count))"
    $lcClose = Read-File (Join-Path $scripts 'local-coop.ps1')
    Check (([regex]::Matches($lcClose, 'CloseMainWindow\(\)')).Count -eq 1 -and ([regex]::Matches($lcClose, 'Request-KitLocalGameClose \$(old|g)\b')).Count -eq 2) 'row 1507: every close of a game goes through Request-KitLocalGameClose (v3 + v4 restart)'
    $r = Restart-KitLocalHost 'C:\not\this.exe' $sleeper.Id 27561 'pw446' 0 $lay -Close $kill -Launch { [pscustomobject]@{ HasExited = $true; Id = 0 } }
    Check ($r.State -eq 'kept' -and -not $sleeper.HasExited) 'row 446: another exe under that process number: never closed'
    $r = Restart-KitLocalHost $sleeperExe $sleeper.Id 27561 'pw446' 0 $lay -CloseSeconds 10 -Close $kill -Launch {
        $global:r446 = @{ Aspect = "$env:HOS_ASPECT"; Out = "$env:HOS_OUTPUT_RES"; Local = "$env:OOT_COOP_LOCAL_HOST"; Pad = "$env:LICHII_COOP_PAD"
            Kb = "$env:LICHII_COOP_KEYBOARD"; Full = "$env:HOS_FULLSCREEN"; Again = "$env:HOS_RESTART_OF"; Color = "$env:LICHII_COOP_COLOR"; Fov = "$env:HOS_FOV_DEFAULT" }
        [pscustomobject]@{ HasExited = $true; Id = 0 } }
    $c1 = $lay.Clients[0]
    Check ($r.State -eq 'restarted' -and $sleeper.HasExited -and $r.Game) 'row 446: game 1 closed and started again'
    Check ($global:r446.Aspect -eq "$($c1[0]):$($c1[1])" -and $global:r446.Out -match '^\d+x\d+$') "row 446: game 1 starts again with its half's shape ($($global:r446.Aspect), $($global:r446.Out))"
    Check ($global:r446.Local -eq '27561:pw446') 'row 446: game 1 hosts the same session again (same port and password: the others join it)'
    Check ($global:r446.Pad -eq '1' -and $global:r446.Kb -eq 'focus' -and $global:r446.Full -eq '0' -and $global:r446.Fov -eq '') 'row 446: game 1 as Start Squadala starts it (controller 1, keyboard, a window, its own Field of view)'
    Check ($global:r446.Again -eq '' -and $global:r446.Color -eq 'blue') 'row 446: no HOS_RESTART_OF of the old game; its kit colour kept'
    Check ("$env:HOS_RESTART_OF" -eq '4242' -and -not $env:OOT_COOP_LOCAL_HOST -and -not $env:HOS_ASPECT) 'row 446: the launcher''s own variables are put back'
    $r = Restart-KitLocalHost $sleeperExe $sleeper.Id 27561 'pw446' 0 $lay -Close $kill -Launch { [pscustomobject]@{ HasExited = $true; Id = 0 } }
    Check ($r.State -eq 'kept' -and $r.Why -match 'not found') 'row 446: game 1 already gone: nothing closed or started'
    $s2 = Start-Process -FilePath 'powershell.exe' -ArgumentList '-NoProfile', '-Command', 'Start-Sleep 120' -WindowStyle Hidden -PassThru
    $r = Restart-KitLocalHost $sleeperExe $s2.Id 27561 'pw446' 0 $lay -CloseSeconds 10 -Close $kill -Launch { $null }
    Check ($r.State -eq 'lost' -and $r.Why -match 'did not start again') 'row 446: the start again failed (twice): said, not hidden'
    Remove-Item -Path env:HOS_RESTART_OF, env:LICHII_COOP_COLOR -ErrorAction SilentlyContinue
    # (lost: the player is told on the screen and in the kit's log, and no game is started without its host)
    $s3 = Start-Process -FilePath 'powershell.exe' -ArgumentList '-NoProfile', '-Command', 'Start-Sleep 120' -WindowStyle Hidden -PassThru
    $global:told446 = @()
    $script:KitLocalNotify = { param($t) $global:told446 += $t }
    $realRestart = ${function:Restart-KitLocalHost}
    ${function:Restart-KitLocalHost} = { param($Exe, $HostPid) @{ State = 'lost'; Game = $null; Why = 'Game 1 did not start again: test.' } }
    # (player 1's part given a shape: the restart runs only then, and the test PC's monitors decide it otherwise; a CI
    # runner's screen gave none, so nothing was restarted or said)
    $realShape = ${function:Get-KitLocalPlayerShape}
    ${function:Get-KitLocalPlayerShape} = { param($Layout, $Player, $Folder) @{ HOS_ASPECT = '960:1080' } }
    $null = @(Add-KitLocalCoop $kit (Join-Path $game 'longshot.exe') 3 27561 'pw-from-game' $s3.Id $result -Restart -Pause 0 6>$null)
    ${function:Restart-KitLocalHost} = $realRestart
    $script:KitLocalNotify = $null
    try { $s3.Kill() } catch { }
    $lostSaid = Read-File $result
    Check ($global:told446.Count -eq 1 -and $global:told446[0] -match 'did not start again' -and $global:told446[0] -match 'Start Squadala') "row 446: lost: the player is told on the screen ($($global:told446 -join ' | '))"
    Check ((Read-File (Join-Path $kit 'logs\local-coop.log')) -match 'game 1 closed to restart and did not start again') 'row 446: lost: the kit''s logs\local-coop.log says it (collect-logs takes logs\*.log)'
    Check ($lostSaid -match '(?m)^started=?$' -and $lostSaid -match '(?m)^failed=2,3?$') "row 446: lost: no game started without its host ($lostSaid)"
    # (still with player 1's shape: without it the test PC's screen decides whether the restart runs at all)
    $null = @(Add-KitLocalCoop $kit (Join-Path $game 'longshot.exe') 2 27561 'pw-from-game' $sleeper.Id $result -Restart -Pause 0 6>$null)
    ${function:Get-KitLocalPlayerShape} = $realShape
    Check ((Read-File $result) -match '(?m)^problem=Game 1 \(process \d+\) was not found') 'row 446: Add-KitLocalCoop -Restart: a restart that did not happen is the page''s problem line; the others still start'
    Check ((Read-File $result) -match '(?m)^failed=2\r?$') 'row 446: Add-KitLocalCoop -Restart: player 2 still tried (this made-up exe does not start)'
    Check ($start.Contains('-Restart:$Restart') -and $start.Contains('[switch]$Restart')) 'row 446: local-coop-start.ps1 passes -Restart on'
    # Split screen: one game for every player (Start-KitLocalSplit), else one window each.
    $exe1 = Join-Path $game 'longshot.exe'
    $answerFile = Join-Path $game 'coop-local-split.txt'
    # (globals: the scriptblocks run inside Start-KitLocalSplit)
    $global:splitSeen = @{}
    $global:splitLaunches = 0
    $global:splitAnswerFile = $answerFile
    function global:New-FakeGame { [pscustomobject]@{ HasExited = $false; Closed = 0 } }
    $close = { param($g) $g.Closed++; $g.HasExited = $true }
    $launchWith = {
        param([string]$Write)
        $global:splitWrite = $Write
        {
            $global:splitLaunches++
            foreach ($k in @('LICHII_COOP_LOCAL_SPLIT', 'HOS_FOV_DEFAULT', 'LICHII_COOP_PAD', 'OOT_COOP_LOCAL_HOST', 'HOS_FULLSCREEN')) {
                $global:splitSeen[$k] = [Environment]::GetEnvironmentVariable($k)
            }
            $global:splitStale = Test-Path -LiteralPath $global:splitAnswerFile
            if ($global:splitWrite) { [System.IO.File]::WriteAllText($global:splitAnswerFile, $global:splitWrite) }
            New-FakeGame
        }
    }
    Write-File (Join-Path $kit 'coop-options.ini') "color = red`r`nlocal_split = off`r`n"
    $global:splitLaunches = 0
    Check ($global:splitLaunches -eq 0) 'split screen off: the game is not started for it'
    # Row 439: off by default (a local co-op start opens a window per player; the one-game split was never seen working in a
    # player's game, and players who pressed 2 said nothing happened). Only local_split = on tries it.
    Write-File (Join-Path $kit 'coop-options.ini') "color = red`r`n"
    Check (-not (Get-KitLocalSplitWanted $kit)) 'row 439: split screen off by default (no local_split line): a window per player'
    $global:splitLaunches = 0
    Check ((Read-File (Join-Path $release 'kit\coop-options.ini')) -notmatch '(?m)^\s*local_split\s*=\s*on') 'row 439: the shipped coop-options.ini does not turn split screen on'
    Write-File (Join-Path $kit 'coop-options.ini') "color = red`r`nlocal_split = on`r`n"   # (the tests below: split screen asked for)
    Check (Get-KitLocalSplitWanted $kit) 'split screen: on with coop-options.ini local_split = on'
    Write-File $answerFile "failed: an old answer`n"
    $env:LICHII_COOP_PAD = 'kept'
    $env:LICHII_COOP_LOCAL_SPLIT = $null
    $env:LICHII_COOP_PAD = $null
    Remove-Item -LiteralPath $answerFile -Force -ErrorAction SilentlyContinue
    $g = $null
    Remove-Item -LiteralPath $answerFile -Force -ErrorAction SilentlyContinue

    # The next local game starts once the one before is past its button prompts (design-crash-0433: the games share
    # cache\prompts\; a second game rewrote the font the first one read, owner crash 04:33 UTC 12-04).
    $wg = Join-Path $root 'waitgame'
    $wlog = Join-Path $wg 'logs\longshot_log.txt'
    $alive = [pscustomobject]@{ HasExited = $false }
    $line = "[19:33:14.6] prompts: xbox icons, 18 buttons on these pad's controls`r`n"
    $since = Get-Date
    Write-File $wlog "start`r`n$line"
    $t = [Diagnostics.Stopwatch]::StartNew()
    $why = Wait-KitLocalPastPrompts $alive $wg $since 1 5 50
    Check ($why -eq 'prompts' -and $t.Elapsed.TotalSeconds -ge 0.9 -and $t.Elapsed.TotalSeconds -lt 4) "row crash-0433: past its prompts: the next game after the pause, not the cap ($why, $([int]$t.Elapsed.TotalMilliseconds) ms)"
    $since = Get-Date
    Write-File $wlog "start`r`nmods: merged`r`n"
    $t = [Diagnostics.Stopwatch]::StartNew()
    $why = Wait-KitLocalPastPrompts $alive $wg $since 0 2 50
    Check ($why -eq 'cap' -and $t.Elapsed.TotalSeconds -ge 1.9) "row crash-0433: no prompts line: the next game at the cap ($why, $([int]$t.Elapsed.TotalMilliseconds) ms)"
    Write-File $wlog "start`r`n$line"
    (Get-Item -LiteralPath $wlog).LastWriteTime = (Get-Date).AddMinutes(-5)   # (the run before's log, not yet moved aside)
    $why = Wait-KitLocalPastPrompts $alive $wg (Get-Date) 0 1 50
    Check ($why -eq 'cap') "row crash-0433: the run before's log (written before the start) does not count ($why)"
    Remove-Item -LiteralPath $wlog -Force
    $why = Wait-KitLocalPastPrompts ([pscustomobject]@{ HasExited = $true }) $wg (Get-Date) 0 30 50
    Check ($why -eq 'exited') "row crash-0433: a game that closed: the next one at once ($why)"
    $since = Get-Date
    $w = New-Object System.IO.FileStream($wlog, [System.IO.FileMode]::Create, [System.IO.FileAccess]::Write, [System.IO.FileShare]::ReadWrite)
    try {
        $bytes = [Text.Encoding]::UTF8.GetBytes("start`r`n$line"); $w.Write($bytes, 0, $bytes.Length); $w.Flush()
        Check (Test-KitLocalPastPrompts $wg $since) 'row crash-0433: the log is read while the game still writes it'
    } finally { $w.Dispose() }
    $lc = Read-File (Join-Path $scripts 'local-coop.ps1')
    Check ($lc -notmatch 'Start-Sleep -Seconds \$Pause') 'row crash-0433: no fixed pause between two games is left'
    Check (([regex]::Matches($lc, 'Wait-KitLocalPastPrompts \$')).Count -ge 2) 'row crash-0433: the restarted game 1 and each further player of Add-KitLocalCoop wait for the prompts'
    # Row 508 (design-fix-508, review-504 section 11): Local Co-op asked for 3 players, only 1 game opened. The start says
    # what it does while it waits, a game that closed right after its start is said (never "placed"), and game 1 (the
    # host) closing during its wait starts nothing more. Fake games ($Launch): no game is started.
    Write-File (Join-Path $kit 'coop-options.ini') "color = red`r`n"
    $exe508 = Join-Path $game 'longshot.exe'
    $global:l508 = @(); $global:l508Dead = @()
    $launch508 = {
        param($exe, $p)
        $global:l508 += $p
        $dead = $global:l508Dead -contains $p
        if (-not $dead) { Write-File (Join-Path (Split-Path -Parent $exe) 'logs\longshot_log.txt') "[0.1] prompts: xbox icons, 18 buttons`r`n" }
        [pscustomobject]@{ HasExited = $dead; Id = 0; ExitCode = $(if ($dead) { 3 } else { $null }) }
    }
    function Invoke-Start508([int]$N) {
    }
    $script:KitLocalProtectedOf = { param($k) '' }
    $script:KitLocalBlockEvents = { param($s) @() }
    # Round 2 (review-fix-local-coop-layouts-p2 item 2): the setup window's looks for player 1 (and 2) through the real
    # starts, fakes for the games. v3: Start-KitLocalCoop.
    $coopWas = Read-File (Join-Path $game 'coop.ini')
    $global:p1Colour = ''; $global:l508 = @(); $global:l508Dead = @()
    $launchLook = { param($exe, $p) if ($p -eq 1) { $global:p1Colour = "$env:LICHII_COOP_COLOR" }; & $launch508 $exe $p }
    $null = Save-KitLocalSetup $kit @{ Players = 2; Split = $false; Layout = 'free'; Monitors = @(); Share = 'side'; Fit = 'fill'
        Looks = @(@{ Name = 'Ann'; Color = 'blue' }, @{ Name = 'Bo'; Color = 'purple' }, @{ Name = ''; Color = '' }, @{ Name = ''; Color = '' }) }
    $p2 = Join-Path $game 'local-players\player2'
    # v4: Start-KitLocalCoopV4 with its Longshot 4 steps faked in this scope.
    & {
        function Get-KitV4ProfileDir($Install, [int]$Player) { Join-Path $root "v4prof$Player" }
        function Get-KitV4Layout($Install, [string]$Profile = '', [switch]$Fresh) {
            [pscustomobject]@{ GameDir = (Join-Path $root 'v4game'); Profile = $Profile; ProfileCoopDir = (Join-Path $Profile 'squadala'); CoopIni = (Join-Path $Profile 'squadala\coop.ini'); RunLog = ''; GameExe = '' }
        }
        function Get-KitV4RunningGames($Dir) { @() }
        function Initialize-KitV4LocalProfile($Install, [int]$Player) { $d = Get-KitV4ProfileDir $Install $Player; New-Item -ItemType Directory -Force -Path $d | Out-Null; $d }
        function Get-KitLocalLayout { @{ Full = @($false, $false, $false, $false) } }
        function Get-KitLocalPlayerShape { @{} }
        function Start-KitV4Play($Layout, $Set) { if ($Layout.Profile -like '*v4prof1') { $global:p1Colour = "$env:LICHII_COOP_COLOR" }; $null }
        function Set-KitLocalWindows { @{ Placed = 0; Closed = @() } }
        Write-File (Join-Path $root 'v4prof1\squadala\coop.ini') "name = Old`r`n"
        $global:p1Colour = ''
        $null = Save-KitLocalSetup $kitV @{ Players = 2; Split = $true; Layout = 'free'; Monitors = @(); Share = 'side'; Fit = 'fill'
            Looks = @(@{ Name = 'Cy'; Color = 'green' }, @{ Name = 'Di'; Color = 'orange' }, @{ Name = ''; Color = '' }, @{ Name = ''; Color = '' }) }
        [void](Start-KitLocalCoopV4 $kitV 'install' 2 6>$null)
    }
    Check ((Read-File (Join-Path $root 'v4prof1\squadala\coop.ini')) -match '(?m)^name = Cy') 'round 2: v4 start: player 1''s window name is in profile 1''s coop.ini'
    Check ((Read-File (Join-Path $kitV 'coop-options.ini')) -match '(?m)^color = green' -and $global:p1Colour -eq 'green') "round 2: v4 start: player 1's window tunic is the kit's color and game 1 starts with it ($($global:p1Colour))"
    Check ((Read-File (Join-Path $root 'v4prof2\squadala\coop.ini')) -match '(?m)^name = Di' -and (Read-File (Join-Path $root 'v4prof2\squadala\coop-player.ini')) -match '(?m)^color = orange') 'round 2: v4 start: player 2''s name in its coop.ini, its tunic in its coop-player.ini'
    Check ((Read-File (Join-Path $kitV 'coop-options.ini')) -notmatch 'local_split') 'round 2: v4 start: split asked, local_split never saved'
    Write-File (Join-Path $game 'coop.ini') $coopWas
    Write-File (Join-Path $kit 'coop-options.ini') "color = red`r`n"
    Remove-Item env:LICHII_COOP_COLOR -ErrorAction SilentlyContinue
    $script:KitLocalSetupLooks = $null; $global:l508 = @(); $global:l508Dead = @()
    Remove-Item -LiteralPath (Join-Path $kit 'logs\local-coop.log') -Force -ErrorAction SilentlyContinue
    $pos = @('KEEP THIS WINDOW OPEN', 'game 1 of 3 started; waiting for it before game 2', 'game 2 of 3 started', 'all 3 games started',
        'placing the windows', 'windows placed', 'load your save') | ForEach-Object {  }
    Check (($pos | Where-Object { $_ -lt 0 }).Count -eq 0 -and (($pos | Sort-Object) -join ',') -eq ($pos -join ',')) "row 508: F1: keep-open line, game p of N, all started, placing, placed, then 'load your save' last ($($pos -join ','))"
    # (condition 2: game 1, the host, closed during its wait: nothing more is started, the start returns no game)
    $global:l508 = @(); $global:l508Dead = @(1)
    Check (@($script:KitLocalClosed) -contains 1) 'row 508: play.ps1 sees the closed host'
    # (a game p > 1 closed during its wait: said at once, the next one still starts)
    $global:l508 = @(); $global:l508Dead = @(2)
    # (the last game closed at its start: not a placed window; found by the settle re-check)
    $global:l508 = @(); $global:l508Dead = @(3)
    $sw = Set-KitLocalWindows @([pscustomobject]@{ HasExited = $false; Id = 0 }, [pscustomobject]@{ HasExited = $true; Id = 0 }) 1
    Check ($sw.Placed -eq 0 -and (@($sw.Closed) -join ',') -eq '2') "row 508: Set-KitLocalWindows: an exited game is Closed, not placed ($($sw.Placed); $(@($sw.Closed) -join ','))"
    # (F3 / condition 6: the cause named only when Defender says so; the pre-start line only for a protected folder)
    $global:block508 = "Controlled Folder Access blocked $game\local-players\player2\longshot.exe from making changes to memory."
    $script:KitLocalBlockEvents = { param($s) @($global:block508) }   # (not $game inside: Get-KitLocalClosedLine's $Game is the process)
    $cl = @(Get-KitLocalClosedLine 2 ([pscustomobject]@{ ExitCode = 1 }) (Join-Path $game 'local-players\player2\longshot.exe') (Get-Date))
    Check ($cl.Count -eq 2 -and $cl[1] -match 'Controlled folder access\) blocked game 2' -and $cl[1] -match 'C:\\Squadala') 'row 508: F3: Defender''s block named, with how to allow it'
    $cl = @(Get-KitLocalClosedLine 3 ([pscustomobject]@{ ExitCode = 1 }) (Join-Path $game 'local-players\player3\longshot.exe') (Get-Date))
    Check ($cl.Count -eq 1) 'row 508: F3: no block for that exe: no cause line'
    $script:KitLocalBlockEvents = { param($s) throw 'no access' }
    Check (@(Get-KitLocalBlocked (Get-Date) @('x')).Count -eq 0) 'row 508: F3: Defender''s log not readable: nothing, no throw'
    # (fix-508-nucleus B1: Longshot 4 runs every player from one exe: the allow line names that exe, not "each player's")
    $v4exe = Join-Path $game 'v4game\longshot-game.exe'
    $global:block508 = "Controlled Folder Access blocked $v4exe from making changes."
    $script:KitLocalBlockEvents = { param($s) @($global:block508) }
    $cl = @(Get-KitLocalClosedLine 2 ([pscustomobject]@{ ExitCode = 1 }) $v4exe (Get-Date) (Join-Path $game 'no-such.log') -Layout v4)
    Check ($cl.Count -eq 2 -and $cl[1] -match 'every player''s game is this one exe' -and $cl[1] -notmatch 'each player') "fix-508-nucleus B1: v4 allow line names the one exe ($($cl -join ' | '))"
    # (review of fix-508-nucleus: the layout comes from the caller, not $Exe's path: a v3 game 1 is the kit's own exe, not
    # local-players\playerN; the block event names each v3 exe, so the allow line is made)
    foreach ($v3 in @(@{ P = 1; Exe = (Join-Path $game 'longshot.exe') }, @{ P = 2; Exe = (Join-Path $game 'local-players\player2\longshot.exe') })) {
        $global:block508 = "Controlled Folder Access blocked $($v3.Exe) from making changes."
        $cl = @(Get-KitLocalClosedLine $v3.P ([pscustomobject]@{ ExitCode = 1 }) $v3.Exe (Get-Date) (Join-Path $game 'no-such.log') -Layout v3)
        Check ($cl.Count -eq 2 -and $cl[1] -match 'each player''s longshot\.exe \(game 1: the kit''s game; games 2 and up: its local-players\\playerN\)' -and $cl[1] -notmatch 'this one exe') "fix-508-nucleus B1: v3 game $($v3.P): allow each player's exe ($($cl -join ' | '))"
    }
    $global:block508 = "Controlled Folder Access blocked $v4exe from making changes."
    $cl = @(Get-KitLocalClosedLine 2 ([pscustomobject]@{ ExitCode = 1 }) $v4exe (Get-Date) (Join-Path $game 'no-such.log'))
    Check ($cl.Count -eq 2 -and $cl[1] -match ([regex]::Escape("> add $v4exe,")) -and $cl[1] -notmatch 'each player|this one exe') "fix-508-nucleus B1: no layout given: the exe only, no layout claimed ($($cl -join ' | '))"
    $lcSrc = [System.IO.File]::ReadAllText((Join-Path $scripts 'local-coop.ps1'))
    $calls = @([regex]::Matches($lcSrc, '@\(Get-KitLocalClosedLine [^\r\n]*') | ForEach-Object { $_.Value })
    Check ($calls.Count -ge 7 -and @($calls | Where-Object { $_ -notmatch ' -Layout v[34]\)$' }).Count -eq 0) "fix-508-nucleus B1: every caller passes its layout ($($calls.Count) calls)"
    Check (@([regex]::Matches($lcSrc, 'function (Start|Add)-KitLocalCoopV4[\s\S]*?\n}') | ForEach-Object { $_.Value } | Where-Object { $_ -match 'Get-KitLocalClosedLine' -and $_ -match ' -Layout v3\)' }).Count -eq 0) 'fix-508-nucleus B1: the v4 starts pass v4'
    $script:KitLocalBlockEvents = { param($s) @() }
    # (fix-508-nucleus B2: a closed game whose log ends in a graphics error: the line quotes it with the GPU memory)
    $script:KitGpuMemoryOf = { @([pscustomobject]@{ Name = 'Test GPU'; GB = 6 }) }
    $gfxLog = Join-Path $game 'gfx508.log'
    Write-File $gfxLog "[info] title`r`n[error] vkAllocateMemory: VK_ERROR_OUT_OF_DEVICE_MEMORY`r`n[info] closing`r`n"
    $cl = @(Get-KitLocalClosedLine 3 ([pscustomobject]@{ ExitCode = 1 }) $v4exe (Get-Date) $gfxLog)
    Check ($cl.Count -eq 2 -and $cl[1] -match 'graphics error' -and $cl[1] -match 'VK_ERROR_OUT_OF_DEVICE_MEMORY' -and $cl[1] -match 'Test GPU 6 GB') "fix-508-nucleus B2: graphics error quoted with the GPU memory ($($cl -join ' | '))"
    Write-File $gfxLog "[info] title`r`n[info] closing`r`n"
    Check (@(Get-KitLocalClosedLine 3 ([pscustomobject]@{ ExitCode = 1 }) $v4exe (Get-Date) $gfxLog).Count -eq 1) 'fix-508-nucleus B2: no graphics error in the log: no line'
    Check ((Get-KitLocalGraphicsError (Join-Path $game 'no-such.log')) -eq '') 'fix-508-nucleus B2: no log: nothing, no throw'
    $script:KitGpuMemoryOf = { @() }
    Check ((Get-KitLocalGpuText) -eq 'GPU memory unknown') 'fix-508-nucleus B2: no GPU read: says unknown'
    $script:KitGpuMemoryOf = $null
    Check (@(Get-KitGpuMemory | Where-Object { -not $_.Name -or $_.GB -le 0 }).Count -eq 0) 'fix-508-nucleus B2: Get-KitGpuMemory on this PC: only named adapters with memory, no throw'
    $script:KitGpuMemoryOf = { @() }   # (the starts below: no card read, so no share; fix-local-games-memory-share-0143)
    # ---- fix-local-games-memory-share-0143: each game of a local session gets its share of the card ----
    $card = { param([double]$Gb) $g = $Gb; { @([pscustomobject]@{ Name = 'Intel UHD'; GB = 0.1 }, [pscustomobject]@{ Name = 'Test GPU'; GB = $g }) }.GetNewClosure() }
    $script:KitGpuMemoryOf = & $card 4
    Check ((Get-KitLocalVramShare 2) -eq 2048) "vram share: 4 GB card, 2 games = 2048 MB ($(Get-KitLocalVramShare 2))"
    Check ((Get-KitLocalVramShare 1) -eq 0) 'vram share: one game = 0 (nothing set)'
    $script:KitGpuMemoryOf = & $card 8
    Check ((Get-KitLocalVramShare 2) -eq 4096) "vram share: 8 GB card, 2 games = 4096 MB (the largest adapter, not the 0.1 GB one)"
    $script:KitGpuMemoryOf = & $card 24
    Check ((Get-KitLocalVramShare 4) -eq 6144) 'vram share: 24 GB card, 4 games = 6144 MB'
    $script:KitGpuMemoryOf = & $card 6
    Check ((Get-KitLocalVramShare 3) -eq 2048) 'vram share: 6 GB card, 3 games = 2048 MB (floor)'
    $script:KitGpuMemoryOf = { @() }
    Check ((Get-KitLocalVramShare 2) -eq 0 -and (Get-KitLocalVramVerdict 2).Line -eq '' -and -not (Get-KitLocalVramVerdict 2).Refuse) 'vram share: no card read = 0, no line, no refusal'
    $script:KitGpuMemoryOf = { @([pscustomobject]@{ Name = 'Intel UHD'; GB = 0.1 }) }
    Check ((Get-KitLocalVramShare 2) -eq 0) 'vram share: 0.1 GB integrated only = 0 (Longshot''s own shared rule)'
    $script:KitGpuMemoryOf = & $card 4
    $v = Get-KitLocalVramVerdict 2
    Check ($v.Refuse -and $v.Line -eq "Local co-op: 2 games need about 4 GB of video memory each; this PC's Test GPU has 4 GB. Play with fewer players on this PC, or online with a second PC.") "vram verdict: 4 GB card, 2 games: refused with the plain line ($($v.Line))"
    $script:KitLocalVramRefuse = $false
    Check (-not (Get-KitLocalVramVerdict 2).Refuse -and (Get-KitLocalVramVerdict 2).Share -eq 2048) 'vram verdict: the one switch (KitLocalVramRefuse off) makes it a warning with the share'
    $script:KitLocalVramRefuse = $true
    $script:KitGpuMemoryOf = & $card 8
    $v = Get-KitLocalVramVerdict 2
    Check (-not $v.Refuse -and $v.Line -eq 'Local co-op: each of the 2 games gets 4096 MB of video memory (Test GPU, 8 GB).') "vram verdict: 8 GB card, 2 games: the share said ($($v.Line))"
    # (Set-KitLocalEnvironment: the share set; the player's own value, environment or file, kept; one game: nothing)
    $vramWas = $script:KitLocalVramAtLoad
    $script:KitLocalVramAtLoad = $null
    $vg = Join-Path $root 'vramgame'; $vp = Join-Path $root 'vramprof'
    New-Item -ItemType Directory -Force -Path $vg, $vp | Out-Null
    Set-KitLocalEnvironment 2 27561 'pw' 0 -VramMB 2048 -GameDir $vg -ProfileDir $vp
    Check ($env:RX_VK_TEST_VRAM_MB -eq '2048') 'vram env: a game of a local session starts with its share'
    Set-KitLocalEnvironment 1 27561 'pw' 0 -GameDir $vg
    Check ($null -eq $env:RX_VK_TEST_VRAM_MB) 'vram env: no share (one game): the name is not set'
    Write-File (Join-Path $vg 'config\longshot_env.txt') "# RX_VK_TEST_VRAM_MB=1`r`nRX_VK_NOOPT=1`r`n"
    Set-KitLocalEnvironment 2 27561 'pw' 0 -VramMB 2048 -GameDir $vg
    Check ($env:RX_VK_TEST_VRAM_MB -eq '2048') 'vram env: a note line naming it is not the player''s value'
    Write-File (Join-Path $vg 'config\longshot_env.txt') "RX_VK_TEST_VRAM_MB = 3000  # mine`r`n"
    Set-KitLocalEnvironment 2 27561 'pw' 0 -VramMB 2048 -GameDir $vg
    Check ($null -eq $env:RX_VK_TEST_VRAM_MB) 'vram env: the player''s config\longshot_env.txt value is kept (the environment would beat it)'
    Write-File (Join-Path $vp 'longshot_env.txt') "RX_VK_NOOPT=1`r`n"
    Set-KitLocalEnvironment 2 27561 'pw' 0 -VramMB 2048 -GameDir $vg -ProfileDir $vp
    Check ($env:RX_VK_TEST_VRAM_MB -eq '2048') 'vram env: the profile''s file is the one the game reads (game_env file_of): no value there, the share'
    Write-File (Join-Path $vp 'longshot_env.txt') "RX_VK_TEST_VRAM_MB=5000`r`n"
    Set-KitLocalEnvironment 2 27561 'pw' 0 -VramMB 2048 -ProfileDir $vp
    Check ($null -eq $env:RX_VK_TEST_VRAM_MB) 'vram env: the player''s profile longshot_env.txt value is kept'
    $script:KitLocalVramAtLoad = '1500'
    Set-KitLocalEnvironment 2 27561 'pw' 0 -VramMB 4096
    Check ($env:RX_VK_TEST_VRAM_MB -eq '1500') 'vram env: the player''s own environment value is kept, never raised'
    Set-KitLocalEnvironment 1 27561 'pw' 0
    Check ($env:RX_VK_TEST_VRAM_MB -eq '1500') 'vram env: one game: the player''s own environment value stays'
    $script:KitLocalVramAtLoad = $null
    Remove-Item env:RX_VK_TEST_VRAM_MB -ErrorAction SilentlyContinue
    Check ($script:KitLocalRunKeys -contains 'RX_VK_TEST_VRAM_MB') 'vram env: a run key, put back after the starts'
    # (fix-local-games-vram-over-allowance-0144: the share also for the v4 game's vram-share.txt, and marked as the kit's)
    Set-KitLocalEnvironment 2 27561 'pw' 0 -VramMB 4096
    Check ($env:OOT_COOP_VRAM_SHARE -eq '4096' -and $script:KitV4VramShareMB -eq 4096) "vram share file: a local game's start carries its share to Start-KitV4Play ($($script:KitV4VramShareMB)) and names it the kit's"
    Set-KitLocalEnvironment 1 27561 'pw' 0
    Check ($null -eq $env:OOT_COOP_VRAM_SHARE -and $script:KitV4VramShareMB -eq 0) 'vram share file: one game: no share, nothing named'
    Check ($script:KitLocalRunKeys -contains 'OOT_COOP_VRAM_SHARE') 'vram share file: OOT_COOP_VRAM_SHARE is a run key, put back after the starts'
    Remove-Item env:RX_VK_TEST_VRAM_MB -ErrorAction SilentlyContinue
    # (v3 start, 8 GB card, 2 games: each game starts with 4096; the name is gone after)
    $global:vramSeen = @{}
    $launchVram = { param($exe, $p) $global:vramSeen[$p] = "$env:RX_VK_TEST_VRAM_MB"; & $launch508 $exe $p }
    $global:l508 = @(); $global:l508Dead = @()
    Check ($null -eq $env:RX_VK_TEST_VRAM_MB) 'vram v3 start: the name is gone from the launcher after the starts'
    # (4 GB card: refused, no game started, the line on the screen and in logs\local-coop.log)
    $script:KitGpuMemoryOf = & $card 4
    $global:l508 = @(); $global:vramSeen = @{}
    Remove-Item -LiteralPath (Join-Path $kit 'logs\local-coop.log') -Force -ErrorAction SilentlyContinue
    # (Add-KitLocalCoop: refused with the result file's problem line; 24 GB card, 3 games: 8192 each)
    $resV = Join-Path $root 'vram-result.txt'
    $global:l508 = @()
    $null = @(Add-KitLocalCoop $kit $exe508 2 27561 'pw508' 0 $resV -Pause 0 -Launch $launchVram -Settle 0 -PlaceSeconds 1 6>$null)
    Check ($global:l508.Count -eq 0 -and (Read-File $resV) -match '(?m)^failed=2\r?$' -and (Read-File $resV) -match '(?m)^problem=Local co-op: 2 games need about 4 GB') "vram v3 add: 4 GB card: no game started, failed=2 and the line as the page's problem"
    $script:KitGpuMemoryOf = & $card 24
    $global:l508 = @(); $global:vramSeen = @{}
    $null = @(Add-KitLocalCoop $kit $exe508 3 27561 'pw508' 0 $resV -Pause 0 -Launch $launchVram -Settle 0 -PlaceSeconds 1 6>$null)
    Check ($global:vramSeen[2] -eq '8192' -and $global:vramSeen[3] -eq '8192') "vram v3 add: 24 GB card, 3 games: games 2 and 3 start with 8192 ($($global:vramSeen[2]), $($global:vramSeen[3]))"
    Check ($null -eq $env:RX_VK_TEST_VRAM_MB) 'vram v3 add: the name is gone after'
    # (v4 start: each profile's builder starts with the share; 4 GB card: none is started)
    & {
        function Get-KitV4ProfileDir($Install, [int]$Player) { Join-Path $root "v4prof$Player" }
        function Get-KitV4Layout($Install, [string]$Profile = '', [switch]$Fresh) {
            [pscustomobject]@{ GameDir = (Join-Path $root 'v4game'); Profile = $Profile; ProfileCoopDir = (Join-Path $Profile 'squadala'); CoopIni = (Join-Path $Profile 'squadala\coop.ini'); RunLog = ''; GameExe = '' }
        }
        function Get-KitV4RunningGames($Dir) { @() }
        function Initialize-KitV4LocalProfile($Install, [int]$Player) { $d = Get-KitV4ProfileDir $Install $Player; New-Item -ItemType Directory -Force -Path $d | Out-Null; $d }
        function Get-KitLocalLayout { @{ Full = @($false, $false, $false, $false) } }
        function Get-KitLocalPlayerShape { @{} }
        function Start-KitV4Play($Layout, $Set) { $global:vramSeen[(Split-Path -Leaf $Layout.Profile)] = "$env:RX_VK_TEST_VRAM_MB"; $null }
        function Set-KitLocalWindows { @{ Placed = 0; Closed = @() } }
        function Get-KitV4GameProcess($b, $s) { [pscustomobject]@{ HasExited = $false; Id = 0 } }
        function Wait-KitV4LocalHost { $true }
        $script:KitGpuMemoryOf = & $card 8
        $global:vramSeen = @{}
        [void](Start-KitLocalCoopV4 $kitV 'install' 2 6>$null)
        Check ($global:vramSeen['v4prof1'] -eq '4096' -and $global:vramSeen['v4prof2'] -eq '4096') "vram v4 start: both profiles' builders start with 4096 ($($global:vramSeen['v4prof1']), $($global:vramSeen['v4prof2']))"
        $script:KitGpuMemoryOf = & $card 4
        $global:vramSeen = @{}
        [void](Start-KitLocalCoopV4 $kitV 'install' 2 6>$null)
        Check ($global:vramSeen.Count -eq 0) 'vram v4 start: 4 GB card, 2 games: no builder started'
        # (fix-local-games-vram-over-allowance-0144, row 1542: the running games, game 1 started alone included, take the share in play)
        foreach ($s in 1..3) { Remove-Item -LiteralPath (Get-KitV4VramFile (Get-KitV4ProfileDir 'install' $s)) -Force -ErrorAction SilentlyContinue }
        $w = @(Set-KitV4RunningVramShare 'install' @(1, 2) 4096)
        $f1 = Get-KitV4VramFile (Get-KitV4ProfileDir 'install' 1)
        Check (($w -join ',') -eq '1,2' -and ([System.IO.File]::ReadAllText($f1)).Trim() -eq '4096' -and -not (Test-Path -LiteralPath (Get-KitV4VramFile (Get-KitV4ProfileDir 'install' 3)))) "vram running: games 1 and 2 that run get the share in their vram-share.txt, no other seat ($($w -join ','))"
        Check (@(Set-KitV4RunningVramShare 'install' @(1, 2) 0).Count -eq 0) 'vram running: no share (no card read): nothing written'
        Write-File (Join-Path (Get-KitV4ProfileDir 'install' 2) 'longshot_env.txt') "RX_VK_TEST_VRAM_MB=3000`r`n"
        Check ((@(Set-KitV4RunningVramShare 'install' @(1, 2) 2730) -join ',') -eq '1') 'vram running: a seat whose player set RX_VK_TEST_VRAM_MB is left alone'
        Remove-Item -LiteralPath (Join-Path (Get-KitV4ProfileDir 'install' 2) 'longshot_env.txt') -Force
    }
    Check ($null -eq $env:RX_VK_TEST_VRAM_MB) 'vram v4 start: the name is gone after'
    # (every start and restart of a local session passes the share: v3/v4 restarts of game 1, seats, adds)
    $lcV = [System.IO.File]::ReadAllText((Join-Path $scripts 'local-coop.ps1'))
    Check (([regex]::Matches($lcV, 'Set-KitLocalEnvironment [^\r\n]*-VramMB ')).Count -eq 5 -and ([regex]::Matches($lcV, '(?m)^\s+[^#\r\n]*Set-KitLocalEnvironment ')).Count -eq 5) 'vram: all 5 game starts of Set-KitLocalEnvironment pass -VramMB'
    Check (([regex]::Matches($lcV, 'Restart-KitLocal(Host|HostV4|SeatV4) [^\r\n]*-VramMB \$vram\.Share')).Count -eq 3) 'vram: the restarts of game 1 (v3, v4) and of a seat (v4) pass the session''s share'
    Check ($lcV -match 'Set-KitV4RunningVramShare \$Install \(@\(@\(1\) \+ \$running\) \| Sort-Object -Unique\) \$vram\.Share') 'vram: the v4 add (Start the games) gives game 1 and every running game the share'
    # (Solo / online / one game: the name is set nowhere else in the kit)
    $other = @(Get-ChildItem -LiteralPath $scripts -Filter '*.ps1' | Where-Object { $_.Name -ne 'local-coop.ps1' -and ([System.IO.File]::ReadAllText($_.FullName)).Contains('RX_VK_TEST_VRAM_MB') } | ForEach-Object { $_.Name })
    Check ($other.Count -eq 0) "vram: no other kit script sets RX_VK_TEST_VRAM_MB (Solo and online untouched) ($($other -join ', '))"
    # (pin: Longshot's switch must still be there; a PIN-v4 bump re-checks vk_memory.cpp test_vram_bytes and updates this)
    $pinC = ((Get-Content -LiteralPath (Join-Path (Split-Path -Parent (Split-Path -Parent $release)) 'hookshot\PIN-v4')) | Where-Object { $_ -like 'commit=*' } | Select-Object -First 1).Substring(7).Trim()
    Check ($script:KitLocalVramPin -eq $pinC) "vram pin: RX_VK_TEST_VRAM_MB checked for hookshot/PIN-v4's commit ($pinC); a bump re-checks vk_memory.cpp test_vram_bytes"
    $lsSrc = $env:SQUADALA_LONGSHOT_SRC
    if ($lsSrc -and (Test-Path -LiteralPath (Join-Path $lsSrc 'gpu\vk\vk_memory.cpp'))) {
        $vm = [System.IO.File]::ReadAllText((Join-Path $lsSrc 'gpu\vk\vk_memory.cpp'))
        Check ($vm -match 'uint64_t test_vram_bytes\(uint64_t heap\)\s*\{[^}]*getenv\("RX_VK_TEST_VRAM_MB"\)') 'vram pin: vk_memory.cpp test_vram_bytes reads RX_VK_TEST_VRAM_MB'
    } else { Write-Host 'skip vk_memory.cpp check (no SQUADALA_LONGSHOT_SRC)' }
    $script:KitGpuMemoryOf = { @() }
    $script:KitLocalVramAtLoad = $vramWas
    $script:KitLocalBlockEvents = { param($s) @() }
    $global:l508 = @(); $global:l508Dead = @()
    $script:KitLocalProtectedOf = { param($k) 'C:\Users\someone\Desktop' }
    $script:KitLocalProtectedOf = $null
    $cfaBefore = $env:OOT_COOP_WC_CFA
    $env:OOT_COOP_WC_CFA = '0'
    $env:OOT_COOP_WC_CFA = '1'
    $env:OOT_COOP_WC_CFA = $cfaBefore
    $script:KitLocalProtectedOf = { param($k) '' }
    # (condition 3: the exit code is kept: the Handle is taken at the start)
    $ec = Start-KitLocalGame 'x' 2 { param($e, $p) Start-Process -FilePath 'powershell.exe' -ArgumentList '-NoProfile', '-Command', 'Start-Sleep -Milliseconds 800; exit 7' -WindowStyle Hidden -PassThru }
    [void]$ec.WaitForExit(30000)
    Check ((Get-KitLocalExitCode $ec) -eq '7') "row 508: condition 3: the exit code of a started game is read after it exits ($(Get-KitLocalExitCode $ec))"
    $lc508 = Read-File (Join-Path $scripts 'local-coop.ps1')
    Check (([regex]::Matches($lc508, 'Start-KitLocalGame \$exeN \$p \$Launch')).Count -eq 1 -and $lc508.Contains('$null = $g.Handle')) 'row 508: condition 3: the launcher starts games through Start-KitLocalGame (Handle taken)'
    # (Add-KitLocalCoop, the in-game page's launcher: condition 7)
    $res508 = Join-Path $game 'local-players\start-result.txt'
    $global:told508 = @()
    $script:KitLocalNotify = { param($t) $global:told508 += $t }   # (no message box in the test)
    $global:l508 = @(); $global:l508Dead = @(2)
    $null = @(Add-KitLocalCoop $kit $exe508 3 27561 'pw508' 0 $res508 -Pause 0 -Launch $launch508 -Settle 0 -PlaceSeconds 1 6>$null)
    $said = Read-File $res508
    Check (($global:l508 -join ',') -eq '2,3' -and $said -match '(?m)^started=3\r?$' -and $said -match '(?m)^failed=2\r?$') "row 508: Add-KitLocalCoop: game 2 closed during game 3's wait: failed, not started ($($said -replace '\r?\n', ' | '))"
    Check ($said -match '(?m)^problem=Local co-op: game 2 closed right after its start') 'row 508: Add-KitLocalCoop: the page''s problem line says it'
    $global:l508 = @(); $global:l508Dead = @(3)
    $null = @(Add-KitLocalCoop $kit $exe508 3 27561 'pw508' 0 $res508 -Pause 0 -Launch $launch508 -Settle 0 -PlaceSeconds 1 6>$null)
    $said = Read-File $res508
    Check ($said -match '(?m)^started=2\r?$' -and $said -match '(?m)^failed=3\r?$' -and $said -match 'game 3 closed right after') "row 508: Add-KitLocalCoop: the last game closed at its start: re-checked after the settle, moved to failed ($($said -replace '\r?\n', ' | '))"
    Check ($global:told508.Count -eq 1 -and $global:told508[0] -match 'game 3 closed right after') 'row 508: Add-KitLocalCoop: a game found closed after the settle is told on the screen (the page may have its answer already)'
    # (review-504 s12: the result is written right after the starts, BEFORE the settle: the page's answer is not
    # delayed; a game closing during the settle rewrites it)
    Remove-Item -LiteralPath $res508 -Force -ErrorAction SilentlyContinue
    $global:snap508 = $null; $global:res508 = $res508
    $realClosed = ${function:Get-KitLocalClosed}
    $global:realClosed508 = $realClosed
    ${function:Get-KitLocalClosed} = { param($Games, $LastStart, $Settle, $Who) $global:snap508 = Read-File $global:res508; & $global:realClosed508 $Games $LastStart $Settle $Who }
    $global:l508 = @(); $global:told508 = @()
    $launchLate = {
        param($exe, $p)
        $global:l508 += $p
        Write-File (Join-Path (Split-Path -Parent $exe) 'logs\longshot_log.txt') "[0.1] prompts: xbox icons, 18 buttons`r`n"
        $g = [pscustomobject]@{ Id = 0; ExitCode = 9 }
        if ($p -eq 3) { $global:die508 = (Get-Date).AddMilliseconds(800); $g | Add-Member ScriptProperty HasExited { (Get-Date) -gt $global:die508 } }
        else { $g | Add-Member NoteProperty HasExited $false }
        $g
    }
    $null = @(Add-KitLocalCoop $kit $exe508 3 27561 'pw508' 0 $res508 -Pause 0 -Launch $launchLate -Settle 3 -PlaceSeconds 1 6>$null)
    ${function:Get-KitLocalClosed} = $realClosed
    $said = Read-File $res508
    Check ($global:snap508 -match '(?m)^started=2,3\r?$' -and $global:snap508 -match '(?m)^failed=\r?$') "row 508 (review s12): start-result.txt is written before the settle wait ($($global:snap508 -replace '\r?\n', ' | '))"
    Check ($said -match '(?m)^started=2\r?$' -and $said -match '(?m)^failed=3\r?$' -and $said -match '(?m)^problem=Local co-op: game 3 closed right after its start \(exit code 9\)') "row 508 (review s12): game 3 closed during the settle: the result rewritten ($($said -replace '\r?\n', ' | '))"
    Check ($global:told508.Count -eq 1 -and $global:told508[0] -match 'game 3 closed') 'row 508 (review s12): and told on the screen (Show-KitLocalProblem)'
    Check ((Read-File (Join-Path $kit 'logs\local-coop.log')) -match 'game 3 closed right after its start \(exit code 9\)') 'row 508 (review s12): and in logs\local-coop.log'
    $global:told508 = @()
    $global:l508 = @(); $global:l508Dead = @()
    $null = @(Add-KitLocalCoop $kit $exe508 3 27561 'pw508' 0 $res508 -Pause 0 -Launch $launch508 -Settle 0 -PlaceSeconds 1 6>$null)
    Check ((Read-File $res508) -match '(?m)^started=2,3\r?$' -and (Read-File $res508) -match '(?m)^failed=\r?$') 'row 508: Add-KitLocalCoop: both started and alive: started=2,3'
    Check ($global:told508.Count -eq 0) 'row 508: Add-KitLocalCoop: nothing closed: nothing told'
    # (rows 557/562: the launcher's word while it works, a working= line alone, replaced by the answer at the end)
    $global:work508 = @(); $global:l508 = @(); $global:l508Dead = @()
    $launchWork = { param($exe, $p) $global:work508 += (Read-File $global:res508); & $launch508 $exe $p }
    $null = @(Add-KitLocalCoop $kit $exe508 3 27561 'pw508' 0 $res508 -Pause 0 -Launch $launchWork -Settle 0 -PlaceSeconds 1 6>$null)
    $said = Read-File $res508
    Check ($global:work508.Count -eq 2 -and $global:work508[0] -match '^working=Starting game 2\.\.\.\r?\n$' -and $global:work508[1] -match '^working=Starting game 3\.\.\.\r?\n$') "rows 557/562: Add-KitLocalCoop: the result file says which game starts while it works ($(($global:work508 -join ' / ') -replace '\r?\n', ''))"
    Check ($said -match '(?m)^started=2,3\r?$' -and $said -notmatch 'working=') 'rows 557/562: Add-KitLocalCoop: the answer replaces the working line'
    $lcWork = Read-File (Join-Path $scripts 'local-coop.ps1')
    $v4Body = [regex]::Match($lcWork, 'function Add-KitLocalCoopV4[\s\S]*?\n}').Value
    Check (([regex]::Matches($v4Body, 'Write-KitLocalWorking \$Result')).Count -eq 6 -and $v4Body.IndexOf('Write-KitLocalWorking') -lt $v4Body.LastIndexOf('WriteAllText($Result')) 'rows 557/562: Add-KitLocalCoopV4: a working line before game 1''s restart, each seat''s restart, the wait for a closed game, profile, start and the placing, all before the answer'
    # (a restarted game 1 that closes during its wait: nothing more is started, the player is told)
    $global:told508 = @()
    $script:KitLocalNotify = { param($t) $global:told508 += $t }
    $realRestart = ${function:Restart-KitLocalHost}
    ${function:Restart-KitLocalHost} = { param($Exe, $HostPid) @{ State = 'restarted'; Game = [pscustomobject]@{ HasExited = $true; Id = 0; ExitCode = 5 }; Why = ''; Since = (Get-Date) } }
    # (player 1's part given a shape, as row 446 above: Add-KitLocalCoop restarts game 1 only then. A CI runner's 1024x768
    # screen tiles 3 players into 512x364 parts with no shape (client 0,0), so nothing was restarted, started or said)
    $realShape = ${function:Get-KitLocalPlayerShape}
    ${function:Get-KitLocalPlayerShape} = { param($Layout, $Player, $Folder) @{ HOS_ASPECT = '960:1080' } }
    $global:l508 = @()
    $null = @(Add-KitLocalCoop $kit $exe508 3 27561 'pw508' 4242 $res508 -Restart -Pause 0 -Launch $launch508 -Settle 0 -PlaceSeconds 1 6>$null)
    ${function:Restart-KitLocalHost} = $realRestart
    ${function:Get-KitLocalPlayerShape} = $realShape
    $script:KitLocalNotify = $null
    $said = Read-File $res508
    Check ($global:l508.Count -eq 0 -and $said -match '(?m)^failed=2,3\r?$' -and $global:told508.Count -eq 1 -and $global:told508[0] -match 'game 1 \(the host\) closed right after its start \(exit code 5\)') "row 508: a restarted game 1 closed during its wait: no other game started, the player told ($($global:told508 -join ' | '))"
    # (condition 4: the hidden launcher's transcript is logs\local-coop-start.log; a problem line still reaches logs\local-coop.log)
    $tl = Join-Path $kit 'logs\local-coop-start.log'
    Start-Transcript -LiteralPath $tl -Append -Force | Out-Null
    try {
        $script:KitLocalNotify = { param($t) }
        Show-KitLocalProblem $kit 'ROW508 PROBLEM WHILE TRANSCRIPT'
        Write-KitLocalLog $kit @('ROW508 LINE WHILE TRANSCRIPT')
        $script:KitLocalNotify = $null
    } finally { Stop-Transcript | Out-Null }
    $ll = Read-File (Join-Path $kit 'logs\local-coop.log')
    Check ($ll.Contains('ROW508 PROBLEM WHILE TRANSCRIPT') -and $ll.Contains('ROW508 LINE WHILE TRANSCRIPT')) 'row 508: condition 4: problem lines reach logs\local-coop.log while the start transcript runs'
    $start508 = Read-File (Join-Path $scripts 'local-coop-start.ps1')
    Check ($start508.Contains("'logs\local-coop-start.log'") -and $start508 -notmatch "Start-Transcript[^\r\n]*local-coop\.log") 'row 508: condition 4: local-coop-start.ps1 transcripts into logs\local-coop-start.log, not local-coop.log'
    Remove-Item -LiteralPath $tl -Force -ErrorAction SilentlyContinue
    $null = & powershell.exe -NoProfile -ExecutionPolicy Bypass -File (Join-Path $scripts 'local-coop-start.ps1') -Kit $kit -Exe (Join-Path $game 'no-such-game.exe') -Players 2 -Port 27561 -Password 'pw508' -Result $res508
    Check ((Read-File $tl) -match 'did not start|no-such-game' -and (Read-File $res508) -match '(?m)^failed=2\r?$') 'row 508: F5: the hidden launcher''s lines are in logs\local-coop-start.log'

    # --- fix-v4-local-pack: player N's mods\ a real copy of player 1's (Longshot 4 never follows a link) ---
    $vh = Join-Path $root 'v4pack'
    $inst = [pscustomobject]@{ Home = $vh }
    $m1 = Join-Path $vh 'profile\mods'
    Write-File (Join-Path $vh 'profile\profile.json') '{ "v": 1, "name": "Squadala", "game": "g", "mods": [ { "id": "local/coop-puppet", "path": "mods/coop-puppet", "on": true } ], "mods_recorded": true }'
    Write-File (Join-Path $vh 'profile\trust.json') '{ "p1": "accepted" }'
    Write-File (Join-Path $m1 'coop-puppet\coop_puppet.json') '{ "pack": 1 }'
    Write-File (Join-Path $m1 'coop-puppet\romfs\a.bin') 'puppet-a'
    Write-File (Join-Path $m1 'OoT Character Select\coop-charsel.txt') 'cs 1'
    Write-File (Join-Path $m1 'seed.lsmod') 'package'
    Write-File (Join-Path $m1 '_coop-puppet.new\coop_puppet.json') 'being made'
    Write-File (Join-Path $m1 'coop-mods.settings.json') 'p1 settings'
    $p2 = Join-Path $vh 'profileB'
    Write-File (Join-Path $p2 'profile.json') '{ "v": 1, "name": "old" }'
    Write-File (Join-Path $p2 'mods\coop-mods.settings.json') 'p2 settings'
    Write-File (Join-Path $p2 'mods\old-mod\x.txt') 'gone'
    Write-File (Join-Path $p2 'mods\_squadala-sync-coop-puppet\half.bin') 'half'
    $out = (Initialize-KitV4LocalProfile $inst 2 6>&1 | Out-String)
    $m2 = Join-Path $p2 'mods'
    $pj2 = [System.IO.File]::ReadAllText((Join-Path $p2 'profile.json')) | ConvertFrom-Json
    Check ((Read-File (Join-Path $m2 'coop-puppet\coop_puppet.json')) -eq '{ "pack": 1 }' -and (Read-File (Join-Path $m2 'coop-puppet\romfs\a.bin')) -eq 'puppet-a' -and -not (Test-Link (Join-Path $m2 'coop-puppet'))) 'local pack: player 2 gets player 1''s co-op pack as a real folder in its own profile'
    Check ((Read-File (Join-Path $m2 'OoT Character Select\coop-charsel.txt')) -eq 'cs 1' -and (Read-File (Join-Path $m2 'seed.lsmod')) -eq 'package') 'local pack: Character Select and a .lsmod come along (same cause)'
    Check (-not (Test-Path -LiteralPath (Join-Path $m2 '_coop-puppet.new')) -and -not (Test-Path -LiteralPath (Join-Path $m2 '_squadala-sync-coop-puppet')) -and -not (Test-Path -LiteralPath (Join-Path $m2 'old-mod'))) 'local pack: no pack being made, no half copy, no mod player 1 has not'
    Check ((Read-File (Join-Path $m2 'coop-mods.settings.json')) -eq 'p2 settings') 'local pack: player 2''s own files at the top of mods stay'
    Check ($pj2.name -eq 'Squadala player 2' -and $pj2.mods[0].path -eq 'mods/coop-puppet' -and $pj2.mods_recorded -eq $true -and $pj2.game -eq 'g' -and (Read-File (Join-Path $p2 'trust.json')) -eq '{ "p1": "accepted" }') 'local pack: profile.json (mods list, recorded, game) and trust.json are player 1''s, the paths now true in player 2''s mods'
    Check ($out -notmatch 'copying') 'local pack: same disk: hard links, no copy line'
    [System.IO.File]::AppendAllText((Join-Path $m1 'coop-puppet\romfs\a.bin'), '+')
    Check ((Read-File (Join-Path $m2 'coop-puppet\romfs\a.bin')) -eq 'puppet-a+') 'local pack: the files are hard links (no 712 MB per player on one disk)'
    Check (@(Sync-KitV4LocalMods (Join-Path $vh 'profile') $p2 2 6>$null).Count -eq 0) 'local pack: the same pack again: nothing done'
    # (a remade pack: swapped in by a rename, as puppet-pack.ps1 does)
    Write-File (Join-Path $vh 'remade\coop_puppet.json') '{ "pack": 2 }'
    Write-File (Join-Path $vh 'remade\romfs\b.bin') 'puppet-b'
    [System.IO.Directory]::Delete((Join-Path $m1 'coop-puppet'), $true)
    Move-Item -LiteralPath (Join-Path $vh 'remade') -Destination (Join-Path $m1 'coop-puppet')
    $re = @(Sync-KitV4LocalMods (Join-Path $vh 'profile') $p2 2 6>$null)
    Check (($re -join '|') -eq 'coop-puppet' -and (Read-File (Join-Path $m2 'coop-puppet\coop_puppet.json')) -eq '{ "pack": 2 }' -and -not (Test-Path -LiteralPath (Join-Path $m2 'coop-puppet\romfs\a.bin'))) 'local pack: a remade pack replaces player 2''s whole copy (old files gone)'
    # (no hard links: copies, one line; no room: one line, game 2 starts without)
    $script:KitLocalLinkFiles = $false
    [System.IO.Directory]::Delete((Join-Path $m2 'coop-puppet'), $true)
    $out = (Sync-KitV4LocalMods (Join-Path $vh 'profile') $p2 2 6>&1 | Out-String)
    Check ($out -match 'player 2: copying the co-op pack \(\d+ MB\)' -and (Read-File (Join-Path $m2 'coop-puppet\romfs\b.bin')) -eq 'puppet-b') 'local pack: another disk: copied, with one line'
    Write-File (Join-Path $m1 'coop-puppet\coop_puppet.json') '{ "pack": 3 }'
    $script:KitLocalFreeBytes = 0
    $out = (Sync-KitV4LocalMods (Join-Path $vh 'profile') $p2 2 6>&1 | Out-String)
    Check ($out -match 'player 2: the co-op pack is not in game 2 \(no room to copy it' -and -not (Test-Path -LiteralPath (Join-Path $m2 'coop-puppet')) -and -not (Test-Path -LiteralPath (Join-Path $m2 '_squadala-sync-coop-puppet')) -and (Test-Path -LiteralPath (Join-Path $m1 'coop-puppet\coop_puppet.json'))) 'local pack: no room: one line, the stale copy goes, game 2 starts without, player 1''s untouched'
    $script:KitLocalLinkFiles = $true; $script:KitLocalFreeBytes = -1
    # (an older kit's junction: only the link goes, then a real copy)
    $p3 = Join-Path $vh 'profileC'
    New-Item -ItemType Directory -Force -Path $p3 | Out-Null
    $null = cmd /c mklink /J (Join-Path $p3 'mods') $m1
    [void](Initialize-KitV4LocalProfile $inst 3 6>$null)
    Check (-not (Test-Link (Join-Path $p3 'mods')) -and (Read-File (Join-Path $p3 'mods\coop-puppet\coop_puppet.json')) -eq '{ "pack": 3 }' -and (Read-File (Join-Path $m1 'coop-mods.settings.json')) -eq 'p1 settings') 'local pack: an older junction is replaced by a real copy, player 1''s mods untouched'
    # --- fix-local-coop-join-wait-0144: the host's shared mod settings (the randomizer's seed) are player 1's in player N's ---
    Write-File (Join-Path $m1 'oot-remake-randomizer\mod.json') '{ "id": "oot-remake-randomizer", "settings": [ { "key": "on", "shared": true }, { "key": "seed", "shared": true }, { "key": "look" } ] }'
    Write-File (Join-Path $m1 'coop-mods.settings.json') '{ "settings": { "oot-remake-randomizer": { "on": "1", "seed": "P1SEED" } } }'
    Write-File (Join-Path $m2 'coop-mods.settings.json') '{ "settings": { "oot-remake-randomizer": { "seed": "OLDSEED", "look": "mine" }, "other": { "k": "v" } } }'
    $out = (Initialize-KitV4LocalProfile $inst 2 6>&1 | Out-String)
    $s2 = ([System.IO.File]::ReadAllText((Join-Path $m2 'coop-mods.settings.json')) | ConvertFrom-Json).settings
    Check ($s2.'oot-remake-randomizer'.seed -eq 'P1SEED' -and $s2.'oot-remake-randomizer'.on -eq '1' -and $s2.'oot-remake-randomizer'.look -eq 'mine' -and $s2.other.k -eq 'v' -and $out -match 'player 2: 2 of the host''s mod settings') 'shared settings: player 2 takes player 1''s seed and switch (an older session''s seed made game 2 build a seed nobody played), its own settings stay'
    Check (@(Sync-KitV4LocalSharedSettings (Join-Path $vh 'profile') $p2 2 6>$null)[-1] -eq 0) 'shared settings: the same again: nothing written'
    Write-File (Join-Path $m1 'coop-mods.settings.json') '{ "settings": {} }'
    Check (@(Sync-KitV4LocalSharedSettings (Join-Path $vh 'profile') $p2 2 6>$null)[-1] -eq 2) 'shared settings: player 1 has none set: player 2''s go too (both the mod''s default)'
    $s2 = ([System.IO.File]::ReadAllText((Join-Path $m2 'coop-mods.settings.json')) | ConvertFrom-Json).settings
    Check ($null -eq $s2.'oot-remake-randomizer'.seed -and $s2.'oot-remake-randomizer'.look -eq 'mine' -and $s2.other.k -eq 'v') 'shared settings: only the shared ones went'
    Write-File (Join-Path $m1 'coop-mods.settings.json') 'not json'
    $before = Read-File (Join-Path $m2 'coop-mods.settings.json')
    Check (@(Sync-KitV4LocalSharedSettings (Join-Path $vh 'profile') $p2 2 6>$null)[-1] -eq 0 -and (Read-File (Join-Path $m2 'coop-mods.settings.json')) -eq $before) 'shared settings: player 1''s file not readable: player 2''s left as it is'
    $script:KitLocalProtectedOf = $null; $script:KitLocalBlockEvents = $null
    # --- Named setups (design-local-display-361 row R4: local_preset_1..3, the setup window's Save as / Delete) ---
    $kitP = Join-Path $root 'kitP'
    New-Item -ItemType Directory -Force -Path $kitP | Out-Null
    Check (@(Get-KitLocalPresets $kitP).Count -eq 0 -and -not (Test-Path -LiteralPath (Join-Path $kitP 'coop-options.ini'))) 'presets: none saved: none listed, nothing written'
    $before = "color = red`r`nlocal_layout = side`r`nlocal_players = 2`r`n"
    Write-File (Join-Path $kitP 'coop-options.ini') $before
    $desk = @{ Players = 3; Split = $false; Layout = 'monitors'; Monitors = @('\\.\DISPLAY2', '', '\\.\DISPLAY1', '\\.\DISPLAY3'); Share = 'stacked'; Fit = '16:9'; Pads = @('keyboard', '00000000000000ab', '', 'x') }
    $r = Save-KitLocalPreset $kitP 'Desk' $desk
    $t = Read-File (Join-Path $kitP 'coop-options.ini')
    Check ($r.Slot -eq 1 -and -not $r.Error -and $t -match '(?m)^local_preset_1 = Desk \| players=3 \| split=off \| layout=monitors \| monitors=\\\\\.\\DISPLAY2,,\\\\\.\\DISPLAY1 \| share=stacked \| fit=16:9 \| pads=keyboard,00000000000000ab,\r?$') "presets: Save as writes local_preset_1, the window's keys, players' lists cut at the count ($($t -replace "`r`n", ' / '))"
    Check ($t.StartsWith($before) -and (Get-KitLocalChoice $kitP).Layout -eq 'side' -and (Get-KitLocalPlayersLast $kitP) -eq 2) 'presets: Save as leaves every other line (the last setup, L) as it was'
    $p = Find-KitLocalPreset $kitP 'DESK'
    Check ($p -and $p.Slot -eq 1 -and $p.Choice.Players -eq 3 -and -not $p.Choice.Split -and $p.Choice.Layout -eq 'monitors' -and (@($p.Choice.Monitors) -join ',') -eq '\\.\DISPLAY2,,\\.\DISPLAY1' -and $p.Choice.Share -eq 'stacked' -and $p.Choice.Fit -eq '16:9' -and (@($p.Choice.Pads) -join ',') -eq 'keyboard,00000000000000ab,') 'presets: load gives the saved setup back (any case)'
    Check ((Get-KitLocalPresetName ' T|V #1; = ') -eq 'TV 1' -and (Get-KitLocalPresetName ('x' * 30)).Length -eq 20) 'presets: a name keeps no line marks (| # ; =) and at most 20 characters'
    Check (-not (Save-KitLocalPreset $kitP ' |#; ' $desk).Slot -and (Save-KitLocalPreset $kitP '' $desk).Error -match 'name') 'presets: no name: nothing saved, the window says so'
    $tv = @{ Players = 2; Split = $true; Layout = 'side'; Monitors = @(); Share = 'side'; Fit = 'fill'; Pads = @('', '') }
    $r2 = Save-KitLocalPreset $kitP 'TV' $tv; $r3 = Save-KitLocalPreset $kitP 'Couch' $desk
    $full = Read-File (Join-Path $kitP 'coop-options.ini')
    $r4 = Save-KitLocalPreset $kitP 'Fourth' $tv
    Check ($r2.Slot -eq 2 -and $r3.Slot -eq 3 -and $r4.Slot -eq 0 -and $r4.Error -match 'Delete one' -and (Read-File (Join-Path $kitP 'coop-options.ini')) -eq $full) 'presets: at most 3: a 4th name is refused and nothing is written'
    $r5 = Save-KitLocalPreset $kitP 'tv' @{ Players = 4; Split = $false; Layout = 'quarters'; Monitors = @('1'); Share = 'side'; Fit = 'fill' }
    $tvNow = Find-KitLocalPreset $kitP 'TV'
    Check ($r5.Slot -eq 2 -and $tvNow.Choice.Players -eq 4 -and $tvNow.Choice.Layout -eq 'quarters' -and @(Get-KitLocalPresets $kitP).Count -eq 3 -and ((Read-File (Join-Path $kitP 'coop-options.ini')) -split 'local_preset_2').Count -eq 2) 'presets: the same name (any case) replaces that setup in its own slot'
    Check (-not (Find-KitLocalPreset $kitP 'Nope') -and -not (Remove-KitLocalPreset $kitP 'Nope').Removed -and -not (Remove-KitLocalPreset $kitP 'Nope').Error) 'presets: an unknown name: none found, Delete takes nothing out'
    Check ((Remove-KitLocalPreset $kitP 'couch').Removed -and -not (Find-KitLocalPreset $kitP 'Couch') -and (Find-KitLocalPreset $kitP 'Desk') -and (Read-File (Join-Path $kitP 'coop-options.ini')) -notmatch 'local_preset_3' -and (Read-File (Join-Path $kitP 'coop-options.ini')).StartsWith($before)) 'presets: Delete takes out only that line'
    Check ((Save-KitLocalPreset $kitP 'Fourth' $tv).Slot -eq 3) 'presets: a deleted slot is free for the next Save as'
    # (lines that are not a setup: an unknown layout, players out of 2-4, slot 4, a name with marks; a key this kit does not know is skipped)
    Write-File (Join-Path $kitP 'coop-options.ini') ("local_preset_1 = Odd | players=2 | layout=zigzag`r`nlocal_preset_2 = Five | players=5 | layout=side`r`nlocal_preset_4 = Far | players=2 | layout=side`r`n" +
        "local_preset_3 = Next | players=2 | layout=free | full=1 | share=diagonal | fit=4:3`r`n")
    $ps = @(Get-KitLocalPresets $kitP)
    Check ($ps.Count -eq 1 -and $ps[0].Name -eq 'Next' -and $ps[0].Choice.Layout -eq 'free' -and $ps[0].Choice.Share -eq 'side' -and $ps[0].Choice.Fit -eq 'fill' -and -not $ps[0].Choice.ContainsKey('Pads')) 'presets: a line that is no setup is not listed; an unknown share/fit/key = the default'
    Check ((Save-KitLocalPreset $kitP 'Desk' $desk).Slot -eq 1 -and -not (ConvertFrom-KitLocalPresetLine 'A#B | players=2 | layout=side')) 'presets: an unreadable line''s slot is taken by Save as; a hand-made name with marks is no setup'
    # (review-fix-local-presets item 1: coop-options.ini read-only or held by another program: nothing in it changes, the
    # window and the console say why; Read-KitLocalIniFile / Write-KitLocalIniFile)
    $optP = Join-Path $kitP 'coop-options.ini'
    Write-File $optP "color = red`r`nLICHII_COOP_NAME = Me`r`nlocal_layout = side`r`nlocal_preset_1 = Desk | players=2 | layout=side`r`n"
    $was = Read-File $optP
    $setupP = @{ Players = 3; Split = $false; Layout = 'free'; Monitors = @(); Share = 'side'; Fit = 'fill'; Looks = @() }
    (Get-Item -LiteralPath $optP).IsReadOnly = $true
    try {
        $rr = Save-KitLocalPreset $kitP 'TV' $tv
        $rd = Remove-KitLocalPreset $kitP 'Desk'
        $rs = Save-KitLocalSetup $kitP $setupP
    } finally { (Get-Item -LiteralPath $optP).IsReadOnly = $false }
    Check ($rr.Slot -eq 0 -and $rr.Error -match 'could not be saved' -and (Read-File $optP) -eq $was) "presets: read-only coop-options.ini: Save as says it was not saved, the file as it was [$($rr.Error)]"
    Check (-not $rd.Removed -and $rd.Error -match 'could not be saved' -and (Find-KitLocalPreset $kitP 'Desk') -and (Read-File $optP) -eq $was) 'presets: read-only: Delete says it was not saved, the setup still there'
    Check ($rs -match 'could not be saved' -and (Read-File $optP) -eq $was) 'presets: read-only: Start''s last setup (Save-KitLocalSetup) says it was not saved, the file as it was'
    $instL = Join-Path $root 'inst-locked'
    Write-File (Join-Path $instL 'coop.ini') "name = Mine`r`ncolor = blue`r`n"
    $lock = [System.IO.File]::Open($optP, 'Open', 'ReadWrite', 'None')
    $lock2 = [System.IO.File]::Open((Join-Path $instL 'coop.ini'), 'Open', 'ReadWrite', 'None')
    try {
        $rr = Save-KitLocalPreset $kitP 'TV' $tv
        $rd = Remove-KitLocalPreset $kitP 'Desk'
        $rs = Save-KitLocalSetup $kitP $setupP
        $thrown = ''; try { Write-KitLocalPlayer $instL $kitP 2 27560 'pw' 0 -V4 } catch { $thrown = "$($_.Exception.Message)" }
    } finally { $lock.Dispose(); $lock2.Dispose() }
    Check ($rr.Slot -eq 0 -and $rr.Error -match 'could not be read' -and (Read-File $optP) -eq $was) "presets: coop-options.ini held by another program: Save as writes nothing (never a file with only its line) [$($rr.Error)]"
    Check (-not $rd.Removed -and $rd.Error -match 'could not be read' -and (Read-File $optP) -eq $was) 'presets: held: Delete says why, the file as it was'
    Check ($rs -match 'could not be read' -and (Read-File $optP) -eq $was) 'presets: held: Save-KitLocalSetup writes nothing, the file as it was'
    Check ($thrown -match 'could not be read' -and (Read-File (Join-Path $instL 'coop.ini')) -eq "name = Mine`r`ncolor = blue`r`n") "presets: a game's coop.ini held: Write-KitLocalPlayer stops, never writes it without its name and look [$thrown]"
    $lsP = Read-File (Join-Path $scripts 'local-setup.ps1')
    Check ($lsP -match 'Save-KitLocalPreset \$Kit \$presetBox\.Text \$state\.Choice' -and $lsP -match 'Remove-KitLocalPreset' -and $lsP -match 'Get-KitLocalPresets \$Kit' -and $lsP -match "'Save as'" -and $lsP -match 'if \(\$r\.Error\) \{ \$why\.Text = \$r\.Error') 'presets: the setup window lists, saves (Save as) and deletes named setups'
    # --- One monitor each: full screen or window per player (design-local-full-per-player, local_full) ---
    $pl = Get-KitLocalPlan $mixed 2 @{ Layout = 'monitors' }
    Check ($pl.Slots[0].Full -and $pl.Slots[1].Full -and -not $pl.Notes) 'local_full (a): none: own monitor each is full screen for both, as before'
    $pl = Get-KitLocalPlan $mixed 2 @{ Layout = 'monitors'; Full = @('window') }
    Check (-not $pl.Slots[0].Full -and ($pl.Slots[0].Rect -join ',') -eq '0,0,1920,1040' -and $pl.Slots[1].Full -and -not $pl.Notes) "local_full (b): window: player 1 a window filling its work area, player 2 full screen ($($pl.Slots[0].Rect -join ','))"
    $pl = Get-KitLocalPlan $m1080 2 @{ Layout = 'side'; Full = @('full', 'full') }
    Check (-not $pl.Slots[0].Full -and -not $pl.Slots[1].Full -and @($pl.Notes).Count -eq 1 -and $pl.Notes[0] -match '^Players 1 and 2 full screen: they share monitor 1' -and -not $pl.Problems) "local_full (c): full on a shared monitor: windows, ONE Note for the monitor ($($pl.Notes -join ' | '))"
    $pl = Get-KitLocalPlan $three 4 @{ Layout = 'monitors'; Full = @('', 'window', '', 'full') }
    Check (-not $pl.Slots[0].Full -and -not $pl.Slots[1].Full -and $pl.Slots[2].Full -and -not $pl.Slots[3].Full -and @($pl.Notes | Where-Object { $_ -match 'Player 4 full screen: shares monitor 1' }).Count -eq 1) "local_full: 4 players on 3 monitors: player 4 shares, said once; player 2 a window; player 3 auto full ($($pl.Notes -join ' | '))"
    $pl = Get-KitLocalPlan $mixed 2 @{ Layout = 'tile'; Monitors = @('1', '2'); Full = @('full', 'full') }
    Check ($pl.Slots[0].Full -and $pl.Slots[1].Full -and $pl.Slots[1].Monitor -eq 2) 'local_full (d): tile with each player alone on a monitor: full asked = full screen'
    $pl = Get-KitLocalPlan $mixed 2 @{ Layout = 'tile'; Monitors = @('1', '2') }
    Check (-not $pl.Slots[0].Full -and -not $pl.Slots[1].Full -and ($pl.Slots[1].Rect -join ',') -eq '1920,0,3840,2160') 'local_full: tile alone on a monitor without local_full: a window filling it, as before'
    $pl = Get-KitLocalPlan $mixed 2 @{ Layout = 'free'; Full = @('full') }
    Check (-not $pl.Slots[0].Full -and $null -eq $pl.Slots[0].Rect -and @($pl.Notes).Count -eq 1 -and $pl.Notes[0] -match 'F11') 'local_full (e): free: no full screen, the free Note (F11) only'
    $pl = Get-KitLocalPlan $mixed 2 @{ Layout = 'monitors'; Full = @('big') }
    Check ($pl.Slots[0].Full -and ($pl.Notes -join ' ') -match 'local_full = big for player 1 is not known') 'local_full: a word not known is auto, said'
    $kitF = Join-Path $root 'kitF'; New-Item -ItemType Directory -Force -Path $kitF | Out-Null
    Write-File (Join-Path $kitF 'coop-options.ini') "local_layout = monitors`r`nlocal_full = Window, , FULL, ,  # mine`r`n"
    $chF = Get-KitLocalChoice $kitF
    Check ((@($chF.Full) -join '|') -eq 'window||full') "local_full (f): read positional, lower case, trailing empties dropped ($(@($chF.Full) -join '|'))"
    Check ((@((Get-KitLocalSetupStart $kitF 2).Full) -join '|') -eq 'window||full') 'local_full: the setup window starts with the saved choice'
    $errF = Save-KitLocalSetup $kitF @{ Players = 2; Split = $false; Layout = 'monitors'; Monitors = @(); Share = 'side'; Fit = 'fill'; Looks = @(); Full = @('full', '', '') }
    Check (-not $errF -and (Read-File (Join-Path $kitF 'coop-options.ini')) -match '(?m)^local_full = full\s*$' -and (@((Get-KitLocalChoice $kitF).Full) -join '|') -eq 'full') "local_full (f): Start saves it, trailing empties trimmed ($errF)"
    $errF = Save-KitLocalSetup $kitF @{ Players = 2; Split = $false; Layout = 'monitors'; Monitors = @(); Share = 'side'; Fit = 'fill'; Looks = @() }
    Check (-not $errF -and (Read-File (Join-Path $kitF 'coop-options.ini')) -match '(?m)^local_full = full\s*$') 'local_full: a caller without Full keeps the saved key'
    Write-File (Join-Path $kitF 'coop-options.ini') "local_layout = monitors`r`nlocal_full = window`r`n"
    $layF = Get-KitLocalLayout 2 -Kit $kitF -Monitors $mixed
    $cF = Get-KitLocalClient $layF.Rects[0] $layF.Frames[0]
    Check (-not $layF.Full[0] -and $layF.Full[1] -and ($layF.Clients[0] -join ',') -eq ($cF -join ',') -and ($layF.Clients[0] -join ',') -ne '1920,1080' -and ($layF.Clients[1] -join ',') -eq '3840,2160') "local_full (g): a window on its own monitor: its client is the work area minus the frame, not the monitor ($($layF.Clients[0] -join 'x'))"
    Check ((Read-File (Join-Path $kitF 'logs\local-coop.log')) -match 'player 1: monitor 1 \(1920x1080, Windows: 1\), at 0,0 1920x1040' -and (Read-File (Join-Path $kitF 'logs\local-coop.log')) -match 'player 2: monitor 2 \(3840x2160, Windows: 2\), full screen') 'local_full: the plan log says window (at ...) and full screen per player'
    $pvF = Get-KitLocalPreviewBoxes $mixed (Get-KitLocalPlan $mixed 3 @{ Layout = 'monitors'; Full = @('window') }) 400 120
    Check (-not $pvF.Players[0].Full -and -not $pvF.Players[0].Alone -and $pvF.Players[1].Full -and $pvF.Players[1].Alone -and -not $pvF.Players[2].Full) 'local_full (h): the picture carries Full and Alone per player (full screen / window labels)'
    $lineF = ConvertTo-KitLocalPresetLine 'Desk' @{ Players = 2; Split = $false; Layout = 'monitors'; Monitors = @(); Share = 'side'; Fit = 'fill'; Full = @('Window', '', 'full') }
    Check ($lineF -match '\| full=window$' -and (@((ConvertFrom-KitLocalPresetLine $lineF).Choice.Full) -join '|') -eq 'window' -and @((ConvertFrom-KitLocalPresetLine 'Old | players=2 | layout=monitors').Choice.Full).Count -eq 0) "local_full: a named setup keeps each player's Screen (cut at the count); an older setup is auto ($lineF)"
    $lsF = Read-File (Join-Path $scripts 'local-setup.ps1')
    Check ($lsF.Contains("label 'Screen' 534") -and $lsF.Contains("combo 534 `$y 104 @('Auto', 'Full screen', 'Window')") -and $lsF.Contains('Full = @(for ($p = 1; $p -le $n; $p++) { $rw = $rows[$p - 1]; "$(@($rw.ScreenValues)')) 'local_full (i): the setup window has a Screen column and its choice carries Full'
    $repoF = Join-Path $release '..\..'
    $twin = 'full screen or window per player'
    Check ($script:KitLocalLayoutWords.monitors -match $twin -and (Read-File (Join-Path $repoF 'hookshot\src\coop_pause_menu.cpp')).Contains('{"monitors", "One monitor each", "One monitor each (' + $twin + ')"') -and (Read-File (Join-Path $release 'kit\coop-options.ini')) -match '(?m)^#\s+local_layout = monitors .*unless local_full says window' -and (Read-File (Join-Path $repoF 'docs\local-coop.md')).Contains('`monitors`: each game on its own monitor, full screen unless `local_full` says `window`')) 'local_full (j): the monitors words are the same in the setup list, the in-game Layout help, coop-options.ini and the doc'
    # (the layout's old names, in every doc, kit text, script and the module's menu words)
    $old = 'Own monitor each|(?i:own monitor each in full screen|full screen, one monitor each)'
    $texts = @(Get-ChildItem -LiteralPath (Join-Path $repoF 'docs'), (Join-Path $release 'kit'), (Join-Path $repoF 'hookshot\src') -Recurse -File | Where-Object { $_.Extension -in '.md', '.txt', '.ini', '.ps1', '.bat', '.cpp', '.h' })
    $texts += Get-Item -LiteralPath (Join-Path $repoF 'README.md')
    $stale = @($texts | Where-Object { (Read-File $_.FullName) -cmatch $old } | ForEach-Object { $_.Name })
    Check ($texts.Count -gt 20 -and $stale.Count -eq 0 -and (Read-File (Join-Path $release 'kit\nucleus\README.txt')).Contains('"One monitor each"') -and (Read-File (Join-Path $repoF 'docs\play-lan.md')).Contains('one monitor each, full screen or a window per player')) "local_full (l): no file keeps the monitors layout's old name; the Nucleus README and play-lan.md say One monitor each ($($stale -join ', '))"
    $sz = [regex]::Match($lsF, 'ClientSize = New-Object System\.Drawing\.Size\((\d+), 640\)')
    $pc = [regex]::Match($lsF, '\$pa = & \$combo (\d+) \$y (\d+) @\(\)')
    Check ($lsF.Contains("'Label', 'Name', 'Color', 'Monitor', 'Screen', 'Pad'") -and $lsF.Contains('if ($c.Split -or $c.Layout -eq ''free'') { foreach ($rw in $rows) { $rw.Screen.Enabled = $false } }') -and $sz.Success -and $pc.Success -and ([int]$pc.Groups[1].Value + [int]$pc.Groups[2].Value) -eq ([int]$sz.Groups[1].Value - 12) -and (Read-File (Join-Path $release 'kit\coop-options.ini')) -match '(?m)^# local_full') 'local_full (k): Screen rows on/off with the player, off for split/free; the Controller column ends 12 px from the edge; coop-options.ini explains local_full'
    # ---- R2 (design-local-seat-reshape): a running seat refit to a new layout ----
    # (classifier: one seat's recorded start against its new shape)
    $kn = @{ State = 'known'; Shape = @{ aspect = '960:1080'; output_res = '960x1080'; window_size = '960x1040'; full = '0'; rect = '0,0,960,1080' }; Placed = '0,0,960,1080' }
    $nw = { param($ch) $n = @{ aspect = '960:1080'; output_res = '960x1080'; window_size = '960x1040'; full = '0'; rect = '0,0,960,1080' }; foreach ($k in $ch.Keys) { $n[$k] = $ch[$k] }; $n }
    $table = @(
        @{ Old = $kn; New = (& $nw @{}); Want = 'same'; What = 'same shape, same place' }
        @{ Old = $kn; New = (& $nw @{ rect = '960,0,960,1080' }); Want = 'move'; What = 'only its rect' }
        @{ Old = @{ State = 'known'; Shape = $kn.Shape; Placed = '5,5,960,1080' }; New = (& $nw @{}); Want = 'move'; What = 'placed elsewhere since' }
        @{ Old = $kn; New = (& $nw @{ aspect = '1920:1080' }); Want = 'restart'; What = 'aspect' }
        @{ Old = $kn; New = (& $nw @{ output_res = '1920x1080' }); Want = 'restart'; What = 'output_res' }
        @{ Old = $kn; New = (& $nw @{ window_size = '1920x1040' }); Want = 'restart'; What = 'window size' }
        @{ Old = $kn; New = (& $nw @{ full = '1' }); Want = 'restart'; What = 'full screen' }
        @{ Old = @{ State = 'unknown'; Shape = @{}; Placed = '' }; New = (& $nw @{ aspect = '1:1' }); Want = 'keep'; What = 'unknown' }
        @{ Old = @{ State = 'own'; Shape = $kn.Shape; Placed = '' }; New = (& $nw @{ aspect = '1:1' }); Want = 'keep'; What = 'own' }
        @{ Old = @{ State = 'known'; Shape = @{ aspect = ''; output_res = ''; window_size = ''; full = '0'; rect = '' }; Placed = '' }; New = (ConvertTo-KitLocalSeatShape @{} $false); Want = 'same'; What = 'free layout, no rect' }
    )
    foreach ($t in $table) { $got = Test-KitLocalReshape $t.Old $t.New; Check ($got -eq $t.Want) "R2 reshape: $($t.What) -> $($t.Want) [$got]" }
    # (the plan of a press: seat 1 restart = the whole session [R3]; -KeepHost; seat 1 own with seat 3 restart)
    $pl = Get-KitLocalReshapePlan @{ 1 = 'same'; 2 = 'restart'; 3 = 'same' } @(2, 3)
    Check (($pl.Want -join ',') -eq '2' -and -not $pl.Whole -and -not @($pl.NotRefit).Count) 'R2 plan: seat 2 alone'
    $pl = Get-KitLocalReshapePlan @{ 1 = 'restart'; 2 = 'same'; 3 = 'keep' } @(3, 2)
    Check (($pl.Want -join ',') -eq '1,2,3' -and $pl.Whole -and -not @($pl.NotRefit).Count) "R2 plan [R3]: seat 1 restart with seat 3 own: 1,2,3, none not refit [$($pl.Want -join ',')|$($pl.NotRefit -join ',')]"
    $pl = Get-KitLocalReshapePlan @{ 1 = 'restart'; 2 = 'restart' } @(2) -KeepHost
    Check (($pl.Want -join ',') -eq '2' -and ($pl.NotRefit -join ',') -eq '1' -and -not $pl.Whole) 'R2 plan: -KeepHost: seat 1 not refit, seat 2 refit'
    $pl = Get-KitLocalReshapePlan @{ 1 = 'keep'; 2 = 'same'; 3 = 'restart' } @(2, 3)
    Check (($pl.Want -join ',') -eq '3' -and ($pl.NotRefit -join ',') -eq '1') 'R2 plan [R3]: seat 1 own + seat 3 restart: 3, notrefit 1'
    Check (((ConvertFrom-KitLocalSeatList ' 3,1;2 9 x') -join ',') -eq '1,2,3') 'R2: -Reshape list read'

    # (run-shape.txt: written at a start, known only for its builder (pid + StartTime), own only for a picture key)
    $profS = Join-Path $root 'v4seat\profileB'
    $tomlS = Join-Path $profS 'settings\settings.toml'
    $toml = { param($fs, $mode, $mon, $cap, $mouse) "[""system/graphics""]`nfullscreen = $fs`nfullscreen_mode = $mode`nfullscreen_monitor_id = ""$mon""`nframe_rate_cap = $cap`n`n[""system/controls""]`nmouse_camera = $mouse`n" }
    Write-File $tomlS (& $toml 'false' 0 'DISPLAY1' 1 1)
    $setS = @(Get-KitV4LocalSet 2 30 -Full)
    $keepS = @($setS | ForEach-Object { if ($_ -like 'keep:*') { $_.Substring(5) } else { $_ } })
    $baseS = Get-KitV4KeepBase $keepS $tomlS
    $bS = [pscustomobject]@{ Id = 4321; StartTime = [datetime]'2026-12-08T10:00:00' }
    $envS = @{ HOS_ASPECT = '960:1080'; HOS_OUTPUT_RES = '960x1080'; OutputSet = 'system/graphics:output_res=960x1080'; HOS_WINDOW_SIZE = '960x1040'; HOS_COOP_WINDOW_RECT = '960,0,960,1080' }
    Check (Save-KitLocalSeatShape $profS $bS $envS $true $baseS) 'R2 run-shape: written'
    Check (-not (Save-KitLocalSeatShape $profS $null $envS $true $baseS)) 'R2 run-shape: no builder, nothing written'
    $fileS = Read-File (Join-Path $profS 'squadala\run-shape.txt')
    Check ($fileS -match '(?m)^builder=4321\r?$' -and $fileS -match '(?m)^full=1\r?$' -and $fileS -match '(?m)^rect=960,0,960,1080\r?$' -and $fileS -match '(?m)^placed=960,0,960,1080\r?$' -and $fileS -match ('(?m)^keep_base=' + [regex]::Escape($baseS) + '\r?$')) "R2 run-shape: builder, full, rect, placed, keep_base [$($fileS -replace '\r?\n', ' | ')]"
    $saveB = (Get-Item function:Get-KitLocalBuilderOf).ScriptBlock
    try {
        $script:bOf = @{ Id = 4321; Start = $bS.StartTime.ToUniversalTime().Ticks }
        Set-Item function:Get-KitLocalBuilderOf { param($GamePid) $script:bOf }
        $sh = Get-KitLocalSeatShape $profS 777
        Check ($sh.State -eq 'known' -and $sh.Shape.aspect -eq '960:1080' -and $sh.Shape.full -eq '1' -and $sh.Placed -eq '960,0,960,1080') "R2 seat: its own builder: known [$($sh.State)]"
        Check ((Test-KitLocalReshape $sh (ConvertTo-KitLocalSeatShape $envS $true)) -eq 'same') 'R2 seat: round trip: the same shape is same'
        Set-KitLocalSeatPlaced $profS @(0, 0, 960, 1080)
        $sh = Get-KitLocalSeatShape $profS 777
        Check ($sh.Placed -eq '0,0,960,1080' -and $sh.Rect -eq '960,0,960,1080' -and (Test-KitLocalReshape $sh (ConvertTo-KitLocalSeatShape $envS $true)) -eq 'move') 'R2 seat: placed= rewritten alone; rect != placed is a move'
        $script:bOf = @{ Id = 4322; Start = $bS.StartTime.ToUniversalTime().Ticks }
        Check ((Get-KitLocalSeatShape $profS 777).State -eq 'unknown') 'R2 seat: another builder pid: unknown'
        $script:bOf = @{ Id = 4321; Start = 5 }
        Check ((Get-KitLocalSeatShape $profS 777).State -eq 'unknown') 'R2 seat: the pid reused (another StartTime): unknown'
        $script:bOf = $null
        Check ((Get-KitLocalSeatShape $profS 777).State -eq 'unknown') 'R2 seat: no builder found: unknown'
        $script:bOf = @{ Id = 4321; Start = $bS.StartTime.ToUniversalTime().Ticks }
        Check ((Get-KitLocalSeatShape (Join-Path $root 'v4seat\profileC') 777).State -eq 'unknown') 'R2 seat: no run-shape.txt: unknown'
        # ([R2] own: a saved picture key only; frame cap and mouse camera keep it known)
        $own = @(
            @{ T = (& $toml 'false' 0 'DISPLAY1' 0 1); Want = 'known'; What = 'frame_rate_cap changed' }
            @{ T = (& $toml 'false' 0 'DISPLAY1' 1 2); Want = 'known'; What = 'mouse_camera changed' }
            @{ T = (& $toml 'true' 0 'DISPLAY1' 1 1); Want = 'own'; What = 'fullscreen changed' }
            @{ T = (& $toml 'false' 1 'DISPLAY1' 1 1); Want = 'own'; What = 'fullscreen_mode changed' }
            @{ T = (& $toml 'false' 0 'DISPLAY2' 1 1); Want = 'own'; What = 'fullscreen_monitor_id changed' }
        )
        foreach ($o in $own) { Write-File $tomlS $o.T; $st = (Get-KitLocalSeatShape $profS 777).State; Check ($st -eq $o.Want) "R2 own [R2]: $($o.What) -> $($o.Want) [$st]" }
    } finally { Set-Item function:Get-KitLocalBuilderOf $saveB }
    # (Start-KitV4Play hands its LONGSHOT_KEEP_BASE to the seat's record)
    $saveSy = (Get-Item function:Sync-KitV4OriginalGame).ScriptBlock
    try {
        Set-Item function:Sync-KitV4OriginalGame { '' }
        $script:KitV4PlayRun = { param($exe, $a, $run) [pscustomobject]@{ Id = 1; Base = $env:LONGSHOT_KEEP_BASE } }
        Write-File $tomlS (& $toml 'false' 0 'DISPLAY1' 1 1)
        $pb = Start-KitV4Play @{ Profile = $profS; Settings = $tomlS; RunLog = (Join-Path $profS 'squadala-run.log'); Program = 'Longshot.exe' } $setS
        Check ($script:KitV4LastKeepBase -and $script:KitV4LastKeepBase -eq $pb.Base -and $script:KitV4LastKeepBase -match 'system/graphics:fullscreen_monitor="DISPLAY1"') "R2: Start-KitV4Play exposes the KEEP_BASE it set [$script:KitV4LastKeepBase]"
    } finally { Set-Item function:Sync-KitV4OriginalGame $saveSy; $script:KitV4PlayRun = $null }

    # (Add-KitLocalCoopV4 on made-up seats: each seat's verdict by its game pid (1000 + player), restarts recorded)
    $fakes = 'Get-KitV4LocalRunning', 'Get-KitV4LocalRunningIds', 'Get-KitLocalLayout', 'Get-KitLocalFps', 'Get-KitV4Layout', 'Write-KitLocalInstances',
        'Get-KitLocalSeatShape', 'Test-KitLocalReshape', 'Restart-KitLocalHostV4', 'Restart-KitLocalSeatV4', 'Wait-KitV4LocalHost', 'Initialize-KitV4LocalProfile',
        'Write-KitLocalPlayer', 'Set-KitLocalEnvironment', 'Start-KitV4Play', 'Get-KitV4GameProcess', 'Initialize-KitLocalWin32', 'Set-KitLocalRunningWindow',
        'Set-KitLocalWindows', 'Get-KitLocalPlayerShape', 'Save-KitLocalSeatShape', 'Set-KitLocalSeatPlaced', 'Get-KitLocalClosedLine', 'Write-KitLocalLog'
    $saveF = @{}
    foreach ($n in $fakes) { $saveF[$n] = (Get-Item "function:$n").ScriptBlock }
    $instS = @{ Home = (Join-Path $root 'v4inst') }
    $resS = Join-Path $root 'v4inst\result.txt'
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $resS) | Out-Null
    $script:KitLocalNotify = { param($t) }
    try {
        Set-Item function:Get-KitV4LocalRunning { param($Install, $Players) @($script:fRun) }
        Set-Item function:Get-KitV4LocalRunningIds { param($Install, $Running) $o = @{}; foreach ($p in @($Running)) { $o[$p] = 1000 + $p }; $o }
        Set-Item function:Get-KitLocalLayout { param($Count) $sl = @(1..4 | ForEach-Object { @{ Full = $false; Player = $_ } }); @{ Rects = @(@(0, 0, 1, 1), @(1, 0, 1, 1), @(2, 0, 1, 1), @(3, 0, 1, 1)); Full = @($false, $false, $false, $false); Plan = @{ Slots = $sl } } }
        Set-Item function:Get-KitLocalFps { 0 }
        Set-Item function:Get-KitV4Layout { param($Install, $Profile) [pscustomobject]@{ Profile = $Profile; ProfileCoopDir = $Profile; ModuleHome = $Profile; GameDir = 'g'; GameExe = 'g\longshot-game.exe'; RunLog = 'r.log' } }
        Set-Item function:Write-KitLocalInstances { }
        Set-Item function:Get-KitLocalSeatShape { param($Profile, $GamePid) @{ State = $script:fV[[int]$GamePid - 1000] } }
        Set-Item function:Test-KitLocalReshape { param($Old, $New) if ($Old.State) { $Old.State } else { 'same' } }
        Set-Item function:Restart-KitLocalHostV4 { $script:fDid += 1; @{ State = $script:fHost; Game = [pscustomobject]@{ Id = 2001; HasExited = $false }; Why = $(if ($script:fHost -ne 'restarted') { 'host why' } else { '' }); Since = (Get-Date); Again = $script:fAgain } }
        Set-Item function:Restart-KitLocalSeatV4 { param($Layout, $Player) $script:fDid += $Player; $s = if ($script:fSeat[$Player]) { $script:fSeat[$Player] } else { 'restarted' }; @{ State = $s; Game = $(if ($s -eq 'restarted') { [pscustomobject]@{ Id = 2000 + $Player; HasExited = $false } } else { $null }); Why = $(if ($s -ne 'restarted') { "seat $Player $s" } else { '' }) } }
        Set-Item function:Wait-KitV4LocalHost { $true }
        Set-Item function:Initialize-KitV4LocalProfile { param($Install, $P) Join-Path $Install.Home "p$P" }
        Set-Item function:Write-KitLocalPlayer { }
        Set-Item function:Set-KitLocalEnvironment { }
        Set-Item function:Start-KitV4Play { param($Layout) $script:fStart += $Layout.Profile; [pscustomobject]@{ Id = 9 } }
        Set-Item function:Get-KitV4GameProcess { [pscustomobject]@{ Id = 3000; HasExited = $false } }
        Set-Item function:Initialize-KitLocalWin32 { }
        Set-Item function:Set-KitLocalRunningWindow { param($ProcessId, $Player) $script:fMoved += $Player }
        Set-Item function:Set-KitLocalWindows { param($Games, $Seconds, $Layout, $Who) $script:fPlaced += @($Who); @{ Placed = @($Who).Count; Closed = @() } }
        Set-Item function:Get-KitLocalPlayerShape { @{ HOS_ASPECT = '1:1' } }
        Set-Item function:Save-KitLocalSeatShape { $true }
        Set-Item function:Set-KitLocalSeatPlaced { }
        Set-Item function:Get-KitLocalClosedLine { 'closed' }
        Set-Item function:Write-KitLocalLog { }
        $add = {
            param([int]$Players, [int[]]$Run, [hashtable]$V, [string]$Reshape = '', [switch]$KeepHost, [switch]$PlaceOnly, [switch]$Restart, [string]$HostState = 'restarted', [hashtable]$Seat = @{})
            $script:fRun = $Run; $script:fV = $V; $script:fHost = $HostState; $script:fSeat = $Seat
            $script:fDid = @(); $script:fStart = @(); $script:fMoved = @(); $script:fPlaced = @()
            Remove-Item -LiteralPath $resS -ErrorAction SilentlyContinue
            $null = @(Add-KitLocalCoopV4 $kit $instS $Players 50123 'pw' 1001 $resS -Reshape $Reshape -KeepHost:$KeepHost -PlaceOnly:$PlaceOnly -Restart:$Restart -PlaceSeconds 1 -Settle 0 6>$null)
            $o = @{ File = (Test-Path -LiteralPath $resS) }
            if ($o.File) { foreach ($l in ([System.IO.File]::ReadAllText($resS) -split "\r?\n")) { if ($l -match '^(\w+)=(.*)$') { $o[$Matches[1]] = $Matches[2] } } }
            $o.Did = ($script:fDid -join ','); $o.Start = @($script:fStart).Count; $o.Moved = (@($script:fMoved | Sort-Object) -join ','); $o.Placed = (@($script:fPlaced) -join ',')
            $o
        }
        $show = { param($o) "restart=$($o.restart) restarted=$($o.restarted) lost=$($o.lost) notrefit=$($o.notrefit) did=$($o.Did) moved=$($o.Moved) placed=$($o.Placed) started=$($o.started) failed=$($o.failed)" }
        $o = & $add 3 @(2, 3) @{ 1 = 'same'; 2 = 'restart'; 3 = 'same' }
        Check ($o.restart -eq '2' -and -not $o.Did -and $o.Moved -eq '1,2,3' -and $o.restarted -eq '' -and $o.notrefit -eq '') "R2 add: a first press asks restart=2, restarts none, moves all [$(& $show $o)]"
        $o = & $add 3 @(2, 3) @{ 1 = 'same'; 2 = 'restart'; 3 = 'same' } '2'
        Check ($o.Did -eq '2' -and $o.restarted -eq '2' -and $o.restart -eq '' -and $o.Moved -eq '1,3' -and $o.Placed -eq '2') "R2 add: seat 2 confirmed: only 2 restarted, host untouched, placed fresh [$(& $show $o)]"
        $o = & $add 3 @(2, 3) @{ 1 = 'same'; 2 = 'restart'; 3 = 'restart' } '2'
        Check ($o.Did -eq '2' -and $o.restart -eq '3') "R2 add: a seat that newly needs it is asked again, not restarted [$(& $show $o)]"
        $o = & $add 3 @(2, 3) @{ 1 = 'restart'; 2 = 'same'; 3 = 'keep' }
        Check ($o.restart -eq '1,2,3' -and -not $o.Did -and $o.notrefit -eq '') "R2 add [R3]: seat 1 known+restart with seat 3 own: restart=1,2,3, notrefit empty [$(& $show $o)]"
        $o = & $add 3 @(3, 2) @{ 1 = 'restart'; 2 = 'same'; 3 = 'keep' } '1,2,3'
        Check ($o.Did -eq '1,2,3' -and $o.restarted -eq '1,2,3' -and $o.notrefit -eq '' -and $o.restart -eq '' -and $o.Moved -eq '' -and $o.Placed -eq '2,3') "R2 add [R3]: seat 1 confirmed: 1 then 2, 3 in start order, own seat 3 included [$(& $show $o)]"
        $o = & $add 3 @(2, 3) @{ 1 = 'restart'; 2 = 'restart'; 3 = 'same' } '2'
        Check (-not $o.Did -and $o.restart -eq '1,2,3') "R2 add: seat 1 needed but not confirmed: nothing restarted, asked again [$(& $show $o)]"
        $o = & $add 2 @(2, 3) @{ 1 = 'same'; 2 = 'same'; 3 = 'restart' }
        Check ($o.restart -eq '3' -and $o.running -eq '2' -and $o.Moved -eq '1,2,3') "R2 add: a seat past Players is judged and asked; running= stays <= Players [$(& $show $o)]"
        $o = & $add 2 @(2, 3) @{ 1 = 'same'; 2 = 'same'; 3 = 'restart' } '3'
        Check ($o.Did -eq '3' -and $o.restarted -eq '3' -and $o.Start -eq 0) "R2 add: a seat past Players restarted when confirmed, nothing started [$(& $show $o)]"
        $o = & $add 3 @(2, 3) @{ 1 = 'same'; 2 = 'restart'; 3 = 'same' } '2' -Seat @{ 2 = 'kept' }
        Check ($o.Did -eq '2' -and $o.restarted -eq '' -and $o.problem -match 'seat 2 kept' -and $o.Moved -eq '1,2,3') "R2 add: kept: moved, problem line [$(& $show $o)] [$($o.problem)]"
        $o = & $add 3 @(2, 3) @{ 1 = 'same'; 2 = 'restart'; 3 = 'restart' } '2,3' -Seat @{ 2 = 'lost' }
        Check ($o.Did -eq '2,3' -and $o.lost -eq '2' -and $o.restarted -eq '3' -and $o.Moved -eq '1') "R2 add: seat 2 lost: lost=2, seat 3 still restarted [$(& $show $o)]"
        $o = & $add 3 @(2) @{ 1 = 'restart'; 2 = 'same' } '1,2' -HostState 'lost'
        Check ($o.Did -eq '1' -and $o.lost -eq '1' -and $o.failed -eq '3' -and $o.Start -eq 0 -and $o.restarted -eq '') "R2 add: seat 1 lost: nothing else restarted or started [$(& $show $o)]"
        # fix-local-coop-builder-held-0152: Longshot itself started game 1 again: alone before, it does not host the session;
        # started by the kit before, its builder still has the session
        $script:fAgain = $true
        $o = & $add 3 @() @{ 1 = 'keep' } -Restart
        Check ($o.Did -eq '1' -and $o.lost -eq '1' -and $o.failed -eq '2,3' -and $o.Start -eq 0 -and $o.problem -match 'without this session') "add: a lone game 1 Longshot started again itself: no other game started [$(& $show $o)] [$($o.problem)]"
        $o = & $add 3 @(2) @{ 1 = 'restart'; 2 = 'same' } '1,2'
        Check ($o.Did -eq '1,2' -and $o.restarted -eq '1,2' -and $o.started -eq '3') "add: a session's game 1 Longshot started again itself: the others follow [$(& $show $o)]"
        $script:fAgain = $false
        $o = & $add 3 @() @{ 1 = 'keep' } -Restart
        Check ($o.restarted -eq '1' -and $o.started -eq '2,3') "add: a lone game 1 our restart started: the others start [$(& $show $o)]"
        $o = & $add 3 @(2) @{ 1 = 'restart'; 2 = 'restart' } -KeepHost -Restart
        Check ($o.restart -eq '2' -and $o.notrefit -eq '1' -and -not $o.Did) "R2 add: -KeepHost first press: restart=2, notrefit=1 [$(& $show $o)]"
        $o = & $add 3 @(2) @{ 1 = 'restart'; 2 = 'restart' } '1,2' -KeepHost -Restart
        Check ($o.Did -eq '2' -and $o.restarted -eq '2' -and $o.notrefit -eq '1') "R2 add: -KeepHost: game 1 never restarted (-Restart ignored), seat 2 refit [$(& $show $o)]"
        $o = & $add 3 @(2, 3) @{ 1 = 'keep'; 2 = 'same'; 3 = 'restart' }
        Check ($o.restart -eq '3' -and $o.notrefit -eq '1') "R2 add [R3]: seat 1 own + seat 3 restart: restart=3, notrefit=1 [$(& $show $o)]"
        $o = & $add 3 @(2) @{ 1 = 'restart'; 2 = 'restart' } '1,2' -PlaceOnly
        Check (-not $o.File -and -not $o.Did -and $o.Start -eq 0 -and $o.Moved -eq '1,2' -and -not $o.Placed) "R2 add [R1]: -PlaceOnly, Players 3 with 2 running: starts nothing, restarts nothing, no result file, both moved [$(& $show $o)]"
        $o = & $add 3 @(2) @{ 1 = 'same'; 2 = 'same' }
        Check ($o.started -eq '3' -and $o.Start -eq 1 -and $o.restart -eq '' -and $o.Placed -eq '3') "R2 add: Start missing games still starts the missing seat [$(& $show $o)]"
    } finally {
        foreach ($n in $saveF.Keys) { Set-Item "function:$n" $saveF[$n] }
        $script:KitLocalNotify = $null
    }
    # (Restart-KitLocalSeatV4 for seat 2: coop.ini written again before the close, a game 2's variables, no host's)
    $ping = Join-Path $env:SystemRoot 'System32\PING.EXE'
    $saveW = (Get-Item function:Write-KitLocalPlayer).ScriptBlock
    try {
        $script:wrote = @()
        Set-Item function:Write-KitLocalPlayer { param($Inst, $Kit, $Player) $script:wrote += $Player }
        $oldS = Start-Process -FilePath $ping -ArgumentList '-n', '60', '127.0.0.1' -WindowStyle Hidden -PassThru
        $script:seen = $null
        $env:OOT_COOP_LOCAL_HOST = $null
        $r = Restart-KitLocalSeatV4 @{ GameExe = $ping; GameDir = (Split-Path -Parent $ping); Profile = (Join-Path $root 'v4seat\profileD'); ProfileCoopDir = 'x' } 2 $oldS.Id 50123 'pw' 30 @{} -CloseSeconds 5 -Close { param($g) $g.Kill(); $true } -Launch { param($p) $script:seen = @{ P = $p; Host = $env:OOT_COOP_LOCAL_HOST; Na = $env:HOS_WINDOW_NOACTIVATE }; 'game 2' } -Kit $kit
        Check ($r.State -eq 'restarted' -and ($script:wrote -join ',') -eq '2' -and $script:seen.P -eq 2 -and -not $script:seen.Host -and $script:seen.Na -eq '1' -and -not $env:HOS_WINDOW_NOACTIVATE) "R2 restart seat 2: coop.ini rewritten, game 2's variables, put back [$($r.State) $($r.Why)]"
        $r = Restart-KitLocalSeatV4 @{ GameExe = $ping } 3 0 1 'pw' 0 @{} -Kit $kit
        Check ($r.State -eq 'kept' -and $r.Why -match '^Game 3 ') "R2 restart seat 3: not found: kept, said as game 3 [$($r.Why)]"
    } finally { Set-Item function:Write-KitLocalPlayer $saveW }
    # (the v3 path: -PlaceOnly does nothing and writes no result; local-coop-start.ps1 passes the switches)
    $resV3 = Join-Path $root 'v3-result.txt'
    $outV3 = @(Add-KitLocalCoop $kit (Join-Path $game 'longshot.exe') 3 50123 'pw' 0 $resV3 -PlaceOnly)
    Check ($outV3.Count -eq 0 -and -not (Test-Path -LiteralPath $resV3)) 'R2: v3 -PlaceOnly: nothing, no result file'
    $lcs = Read-File (Join-Path $scripts 'local-coop-start.ps1')
    Check ($lcs -match '\[string\]\$Reshape' -and $lcs -match '\[switch\]\$KeepHost' -and $lcs -match '\[switch\]\$PlaceOnly' -and $lcs -match '-Reshape \$Reshape -KeepHost:\$KeepHost -PlaceOnly:\$PlaceOnly' -and $lcs -match 'if \(\$Result -and -not \$PlaceOnly\)') 'R2: local-coop-start.ps1 takes -Reshape, -KeepHost, -PlaceOnly and passes them on'
    # --- Window memory (design-local-coop-remember-0143 phase 1, patch-v4 0049): window-now.txt folded per plan slot ---
    $wn = ConvertFrom-KitLocalWindowNow "rect=-1900,10,960,1040`r`nfull=1`r`nmonitor_id=\\?\DISPLAY#X#1`r`nmonitor_rect=-1920,0,1920,1080`r`ndpi=144`r`n"
    Check ($wn -and ($wn.Rect -join ',') -eq '-1900,10,960,1040' -and $wn.Full -and ($wn.MonitorRect -join ',') -eq '-1920,0,1920,1080' -and $wn.Dpi -eq 144 -and $wn.MonitorId -eq '\\?\DISPLAY#X#1') 'memory: window-now.txt read'
    Check (-not (ConvertFrom-KitLocalWindowNow "rect=0,0,63,400`nfull=0") -and -not (ConvertFrom-KitLocalWindowNow "rect=0,0,640,400") -and -not (ConvertFrom-KitLocalWindowNow "rect=0,0,640,400`nfull=2") -and -not (ConvertFrom-KitLocalWindowNow '')) 'memory: a window-now.txt with no valid rect= and full= is none (the patch''s rule)'
    $memMon = @((New-FakeMonitor 1 0 0 1920 1080 96 $true 40), (New-FakeMonitor 2 1920 0 2560 1440 144))
    $lay = Get-KitLocalLayout 2 -Monitors $memMon
    $k2 = $lay.Plan.Slots[1].Key
    Check ($k2 -eq '2|tile|\\.\DISPLAY1|960,0,960,1040|0' -and $lay.Plan.Slots[0].Key -eq '2|tile|\\.\DISPLAY1|0,0,960,1040|0' -and ($lay.Plan.Slots[1].SlotRect -join ',') -eq '960,0,960,1040') "memory: each plan slot has its key (players|layout|monitor|slot from the monitor's corner|full) [$k2]"
    $moved = @((New-FakeMonitor 1 100 0 1920 1080 96 $true 40), (New-FakeMonitor 2 2020 0 2560 1440 144))
    Check ((Get-KitLocalLayout 2 -Monitors $moved).Plan.Slots[1].Key -eq $k2 -and (Get-KitLocalLayout 3 -Monitors $memMon).Plan.Slots[1].Key -ne $k2) 'memory: the same slot on a moved monitor keeps its key; another player count is another slot'
    $seat = @{ slot = $k2; slot_rect = '960,0,960,1040'; slot_full = '0' }
    $nowAt = { param($r, $f) @{ Rect = $r; Full = $f; MonitorRect = @(0, 0, 1920, 1080); Dpi = 96; MonitorId = 'id1' } }
    $old = @(@{ Key = 'other'; Rect = @(1, 2, 640, 480); Full = $false; MonitorRect = @(0, 0, 1920, 1080); Dpi = 96; MonitorId = '' })
    $mg = Merge-KitLocalPlace $old (& $nowAt @(200, 100, 800, 600) $false) $seat
    Check ($mg.Count -eq 2 -and $mg[0].Key -eq $k2 -and ($mg[0].Rect -join ',') -eq '200,100,800,600' -and $mg[1].Key -eq 'other') 'memory: a moved window: its slot''s entry, newest first, the others kept'
    $mg2 = Merge-KitLocalPlace $mg (& $nowAt @(963, 4, 958, 1040) $false) $seat
    Check ($mg2.Count -eq 1 -and $mg2[0].Key -eq 'other') 'memory [note 2]: a window at its slot''s place (WM_CLOSE writes always; a few px off) forgets the slot''s entry'
    Check ((Merge-KitLocalPlace @() (& $nowAt @(960, 0, 960, 1040) $true) $seat).Count -eq 1) 'memory: full screen by hand on a window slot is remembered'
    Check ((Merge-KitLocalPlace @() (& $nowAt @(0, 0, 1920, 1040) $true) @{ slot = 'f'; slot_rect = '0,0,1920,1040'; slot_full = '1' }).Count -eq 0) 'memory: a full-screen slot still full screen: nothing to remember'
    Check ((Merge-KitLocalPlace @() (& $nowAt @(2, 1, 1918, 1040) $false) @{ slot = 'f'; slot_rect = '0,0,1920,1040'; slot_full = '1' }).Count -eq 0) 'memory (rc-0144-4): a full-screen slot whose window was left at its own place (full screen not taken, closed or crashed first): nothing to remember'
    Check ((Merge-KitLocalPlace @() (& $nowAt @(200, 100, 800, 600) $false) @{ slot = 'f'; slot_rect = '0,0,1920,1040'; slot_full = '1' }).Count -eq 1) 'memory: a full-screen slot made a smaller window by hand is remembered'
    $nowM2 = @{ Rect = @(2100, 200, 1280, 760); Full = $true; MonitorRect = @(1920, 0, 2560, 1440); Dpi = 144; MonitorId = 'id2' }
    $mgF = Merge-KitLocalPlace @() $nowM2 @{ slot = 'f'; slot_rect = '0,0,1920,1040'; slot_full = '1' }
    Check ($mgF.Count -eq 1 -and $mgF[0].Full -and ($mgF[0].MonitorRect -join ',') -eq '1920,0,2560,1440') 'memory: a full-screen slot put full screen on another monitor by hand is remembered there'
    Check ((Merge-KitLocalPlace $old (& $nowAt @(200, 100, 800, 600) $false) @{ rect = '1,1,640,480' }).Count -eq 1) 'memory: no slot= in run-shape.txt (an older start): nothing folded'
    $many = @(1..9 | ForEach-Object { @{ Key = "k$_"; Rect = @(0, 0, 640, 480); Full = $false; MonitorRect = $null; Dpi = 0; MonitorId = '' } })
    $profM = Join-Path $root 'memseat\profileB'
    Save-KitLocalPlaces $profM $many
    $rd = Read-KitLocalPlaces $profM
    Check ($rd.Count -eq 8 -and $rd[0].Key -eq 'k1') "memory: window-places.txt keeps the newest 8 [$($rd.Count)]"
    Save-KitLocalPlaces $profM @()
    # (end to end: a start records the slot, the game writes window-now.txt, the next layout folds it and takes the place)
    $bM = [pscustomobject]@{ Id = 99; StartTime = [datetime]'2026-12-12T10:00:00' }
    Check (Save-KitLocalSeatShape $profM $bM @{ HOS_COOP_WINDOW_RECT = '960,0,960,1040' } $false '' $lay.Plan.Slots[1]) 'memory: run-shape.txt written with its slot'
    $rsM = Read-File (Join-Path $profM 'squadala\run-shape.txt')
    Check ($rsM.Contains("slot=$k2") -and $rsM -match '(?m)^slot_rect=960,0,960,1040\r?$' -and $rsM -match '(?m)^slot_full=0\r?$') 'memory: run-shape.txt slot=, slot_rect=, slot_full='
    $nowF = Join-Path $profM 'squadala\window-now.txt'
    Write-File $nowF "rect=2100,200,1280,760`nfull=0`nmonitor_id=id2`nmonitor_rect=1920,0,2560,1440`ndpi=144`n"
    $lay = Get-KitLocalLayout 2 -Monitors $memMon -Profiles @('', $profM)
    $s2 = $lay.Plan.Slots[1]
    Check ($s2.Own -and ($lay.Rects[1] -join ',') -eq '2100,200,1280,760' -and $s2.Monitor -eq 2 -and $lay.Dpis[1] -eq 144 -and -not $lay.Full[1] -and -not (Test-Path -LiteralPath $nowF)) "memory: game 2 moved to monitor 2 by hand comes back there (folded, window-now.txt removed) [$($lay.Rects[1] -join ',')]"
    Check (-not $lay.Plan.Slots[0].Own -and ($lay.Rects[0] -join ',') -eq '0,0,960,1040') 'memory: game 1 with no profile given keeps the plan''s place'
    $shM = Get-KitLocalPlayerShape $lay 2 $root
    Check ($shM['HOS_COOP_WINDOW_RECT'] -eq '2100,200,1280,760' -and ($lay.Clients[1] -join ',') -eq ((Get-KitLocalClient @(2100, 200, 1280, 760) (Get-KitLocalFrame 144)) -join ',')) "memory: the own place is the start's rect and picture size [$($shM['HOS_COOP_WINDOW_RECT'])]"
    $lay2 = Get-KitLocalLayout 2 -Monitors $memMon -Profiles @('', $profM)
    Check ($lay2.Plan.Slots[1].Own -and ($lay2.Rects[1] -join ',') -eq '2100,200,1280,760') 'memory: still there at the start after (no window-now.txt: the remembered entry)'
    Check (-not (Get-KitLocalLayout 3 -Monitors $memMon -Profiles @('', $profM)).Plan.Slots[1].Own) 'memory: another setup (3 players): the plan''s place; the entry is kept for its slot'
    $lay3 = Get-KitLocalLayout 2 -Monitors @($memMon[0]) -Profiles @('', $profM)
    Check (-not $lay3.Plan.Slots[1].Own -and $lay3.OwnNotes.Count -eq 1 -and $lay3.OwnNotes[0] -match 'not connected' -and (Read-KitLocalPlaces $profM).Count -eq 1) "memory: its monitor unplugged: the plan's place, said why, the entry kept [$($lay3.OwnNotes -join ' | ')]"
    Save-KitLocalPlaces $profM @(@{ Key = $k2; Rect = @(1880, 200, 640, 480); Full = $false; MonitorRect = @(0, 0, 1920, 1080); Dpi = 96; MonitorId = '' })
    $lay4 = Get-KitLocalLayout 2 -Monitors $memMon -Profiles @('', $profM)
    Check (-not $lay4.Plan.Slots[1].Own -and $lay4.OwnNotes[0] -match 'not on the screen') 'memory: a place with less than 100 px on its monitor is not used'
    Save-KitLocalPlaces $profM @(@{ Key = $k2; Rect = @(980, 20, 900, 1000); Full = $true; MonitorRect = @(0, 0, 1920, 1080); Dpi = 96; MonitorId = '' })
    $lay5 = Get-KitLocalLayout 2 -Monitors $memMon -Profiles @('', $profM)
    Check ($lay5.Plan.Slots[1].Own -and $lay5.Full[1] -and (Get-KitLocalSlotFull $lay5 2) -and ($lay5.Plan.Slots[1].Screen -join ',') -eq '0,0,1920,1080' -and ($lay5.Clients[1] -join ',') -eq '1920,1080') 'memory: full screen remembered: a full slot on its monitor (started windowed at its place first)'
    Write-File $nowF "rect=5,5,700,500`nfull=0`nmonitor_rect=0,0,1920,1080`n"
    $lay6 = Get-KitLocalLayout 2 -Monitors $memMon -Profiles @('', $profM) -Forget
    Check (-not $lay6.Plan.Slots[1].Own -and ($lay6.Rects[1] -join ',') -eq '960,0,960,1040' -and -not (Test-Path -LiteralPath $nowF) -and (Read-KitLocalPlaces $profM).Count -eq 0) 'memory: Place the windows (-Forget): the setup''s place, window-now.txt removed unread, the slot''s entry gone'
    # (rc-0144-4, 12-20: the monitors the setup names (local_monitors) win over a place left on another monitor; an entry
    # an older kit kept for a full-screen slot (a window at the slot's own place) is forgotten)
    $kitN = Join-Path $root 'memnamed'
    Write-File (Join-Path $kitN 'coop-options.ini') "local_layout = monitors`r`nlocal_monitors = \\.\DISPLAY1, \\.\DISPLAY2`r`n"
    $layN = Get-KitLocalLayout 2 -Kit $kitN -Monitors $memMon
    $sN = $layN.Plan.Slots[1]
    Check ($sN.Named -and $sN.Full -and $sN.Monitor -eq 2 -and -not (Get-KitLocalLayout 2 -Monitors $memMon).Plan.Slots[1].Named) "named: a slot on the monitor local_monitors names is Named; none named without the key [$($sN.Key)]"
    Save-KitLocalPlaces $profM @(@{ Key = $sN.Key; Rect = @($sN.Rect); Full = $false; MonitorRect = @(1920, 0, 2560, 1440); Dpi = 144; MonitorId = '' })
    $layS = Get-KitLocalLayout 2 -Kit $kitN -Monitors $memMon -Profiles @('', $profM)
    Check (-not $layS.Plan.Slots[1].Own -and $layS.Full[1] -and (Read-KitLocalPlaces $profM).Count -eq 0) 'memory (rc-0144-4): an old entry of a full-screen slot (a window at its own place): forgotten, full screen again'
    Save-KitLocalPlaces $profM @(@{ Key = $sN.Key; Rect = @(100, 100, 876, 736); Full = $false; MonitorRect = @(0, 0, 1920, 1080); Dpi = 96; MonitorId = '' })
    $layO = Get-KitLocalLayout 2 -Kit $kitN -Monitors $memMon -Profiles @('', $profM)
    Check (-not $layO.Plan.Slots[1].Own -and $layO.Plan.Slots[1].Monitor -eq 2 -and $layO.Full[1] -and @($layO.OwnNotes)[0] -match 'another monitor than the setup' -and (Read-KitLocalPlaces $profM).Count -eq 0) "memory (rc-0144-4): a place on another monitor than local_monitors names: not used, said, forgotten [$(@($layO.OwnNotes) -join ' | ')]"
    Save-KitLocalPlaces $profM @(@{ Key = $sN.Key; Rect = @(2000, 100, 1280, 760); Full = $false; MonitorRect = @(1920, 0, 2560, 1440); Dpi = 144; MonitorId = '' })
    $layM = Get-KitLocalLayout 2 -Kit $kitN -Monitors $memMon -Profiles @('', $profM)
    Check ($layM.Plan.Slots[1].Own -and ($layM.Rects[1] -join ',') -eq '2000,100,1280,760' -and -not $layM.Full[1]) 'memory: a place moved on the named monitor is still the player''s own'
    Save-KitLocalPlaces $profM @()
    Set-KitLocalSeatPlaced $profM @(0, 0, 960, 1040) (Get-KitLocalLayout 3 -Monitors $memMon).Plan.Slots[0]
    $rsM = Read-File (Join-Path $profM 'squadala\run-shape.txt')
    Check ($rsM -match '(?m)^slot=3\|tile\|' -and ([regex]::Matches($rsM, '(?m)^slot=')).Count -eq 1 -and $rsM -match '(?m)^placed=0,0,960,1040\r?$') 'memory: a seat the mover put in another slot is folded under that slot'
    Set-KitLocalEnvironment 2 27561 'pw' 0 @{} -ProfileDir $profM
    Check ($env:HOS_COOP_WINDOW_STATE -eq (Join-Path $profM 'squadala\window-now.txt')) 'memory: a v4 local co-op game gets HOS_COOP_WINDOW_STATE'
    Set-KitLocalEnvironment 2 27561 'pw' 0
    Check (-not $env:HOS_COOP_WINDOW_STATE -and $script:KitLocalRunKeys -contains 'HOS_COOP_WINDOW_STATE') 'memory: no profile (v3, split screen): none; a run key, so no game started alone inherits it'
    $lcMem = [System.IO.File]::ReadAllText((Join-Path $scripts 'local-coop.ps1'))
    $addBody = [regex]::Match($lcMem, 'function Add-KitLocalCoopV4[\s\S]*?\n}').Value
    Check ($addBody -match '\$placePress = -not \$PlaceOnly' -and $addBody -match '-Forget:\$placePress' -and $addBody.Contains('.Own) { $v = ''move'' }')) 'memory [note 1]: Start missing games folds the running seats first; Place the windows forgets; an own place is never a restart'
    Check (([regex]::Matches($lcMem, '-ProfileDir \$')).Count -eq 3) 'memory: every v4 local co-op start sets the state file (start, start missing, restart)'
    # --- Monitor identity (design-local-coop-remember-0143 phase 2): local_monitor_ids, id slot keys, places by id ---
    function New-IdMonitor([int]$I, [string]$Id, [int]$X, [int]$W = 1920, [int]$H = 1080, [bool]$Primary = $false) {
        $m = New-FakeMonitor $I $X 0 $W $H 96 $Primary 40; $m.Id = $Id; $m
    }
    $idA = '\\?\DISPLAY#GSM5B09#5&2a2f8b0e&0&UID4353#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}'
    $idB = '\\?\DISPLAY#DEL41A8#5&2a2f8b0e&0&UID4357#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}'
    Check ((ConvertTo-KitLocalMonitorId " $idA ") -eq $idA -and (ConvertTo-KitLocalMonitorId "a`tb") -eq '' -and (ConvertTo-KitLocalMonitorId '') -eq '') 'identity: an id is trimmed; one with a control character is none (hos_monitor_copy_id)'
    $idsText = ConvertTo-KitLocalMonitorIds @('\\.\DISPLAY1', '\\.\DISPLAY2', '') @($idA, $idB, '')
    $back = ConvertFrom-KitLocalMonitorIds $idsText @('\\.\DISPLAY1', '\\.\DISPLAY2')
    Check ($idsText -notmatch '[#;|\s]' -and $back.Count -eq 2 -and $back[0] -eq $idA -and $back[1] -eq $idB) "identity: local_monitor_ids round trip; no # ; | or space in the value [$idsText]"
    $stale = ConvertFrom-KitLocalMonitorIds $idsText @('\\.\DISPLAY2', '\\.\DISPLAY2')
    Check ($stale[0] -eq '' -and $stale[1] -eq $idB -and (ConvertFrom-KitLocalMonitorIds 'junk,%zz+%zz' @('a', 'b'))[1] -eq '') 'identity: an id whose local_monitors entry changed (Linux, a hand edit) is not used; a bad value is none'
    Check ((ConvertTo-KitLocalMonitorIds @('\\.\DISPLAY1', '') @('', '')) -eq '') 'identity: no ids: an empty local_monitor_ids'
    # (renumbered: A was DISPLAY2 on the right, now it is DISPLAY2... named DISPLAY1 on the left; B the other way)
    $was = @((New-IdMonitor 1 $idB 0 1920 1080 $true), (New-IdMonitor 2 $idA 1920 2560 1440))
    $now = @((New-IdMonitor 1 $idA 0 2560 1440 $true), (New-IdMonitor 2 $idB 2560 1920 1080))
    $now[0].Name = '\\.\DISPLAY1'; $now[1].Name = '\\.\DISPLAY2'
    Check ((Find-KitLocalMonitor $now '\\.\DISPLAY2' $idA).Index -eq 1 -and (Find-KitLocalMonitor $now '\\.\DISPLAY2' '').Index -eq 2) 'identity: a monitor is found by its id first, wherever Windows numbers it now (no id: the name, as before)'
    $gone = @((New-IdMonitor 1 $idB 0 1920 1080 $true))
    $gone[0].Name = '\\.\DISPLAY2'
    Check ($null -eq (Find-KitLocalMonitor $gone '\\.\DISPLAY2' $idA) -and (Find-KitLocalMonitor $gone '\\.\DISPLAY2' '').Index -eq 1) 'identity: its id gone: not connected (never another monitor that now has its name)'
    $twice = @((New-IdMonitor 1 $idA 0), (New-IdMonitor 2 $idA 1920))
    Check ((Find-KitLocalMonitor $twice '2' $idA).Index -eq 2 -and (Find-KitLocalMonitor $memMon '\\.\DISPLAY2' $idA).Index -eq 2) 'identity: an id two monitors have, or monitors with no ids: the name or number as before'
    $kitI = Join-Path $root 'kit-ids'
    Write-File (Join-Path $kitI 'coop-options.ini') "local_layout = monitors`r`nlocal_monitors = \\.\DISPLAY1, \\.\DISPLAY2`r`nlocal_monitor_ids = $(ConvertTo-KitLocalMonitorIds @('\\.\DISPLAY1', '\\.\DISPLAY2') @($idB, $idA))`r`nlocal_full = window, window`r`n"
    $chI = Get-KitLocalChoice $kitI
    $plI = Get-KitLocalPlan $now 2 $chI
    Check ($chI.MonitorIds[1] -eq $idA -and $plI.Slots[0].Monitor -eq 2 -and $plI.Slots[1].Monitor -eq 1 -and -not $plI.Problems) "identity: renumbered monitors keep their players (player 1 on B, player 2 on A) [$($plI.Slots[0].Monitor),$($plI.Slots[1].Monitor)]"
    $plG = Get-KitLocalPlan $gone 2 $chI
    Check ($plG.Problems.Count -ge 1 -and $plG.Problems[0] -match "Player 2's monitor .* is not connected" -and $plG.Slots[1].Monitor -eq 1) "identity: player 2's monitor unplugged: a Problem, player 2 on the other monitor [$($plG.Problems -join ' | ')]"
    $layW = Get-KitLocalLayout 2 -Monitors $was -Kit $kitI
    $layN = Get-KitLocalLayout 2 -Monitors $now -Kit $kitI
    Check ($layW.Plan.Slots[1].Key -eq $layN.Plan.Slots[1].Key -and $layN.Plan.Slots[1].Key.Contains($idA) -and $layN.Plan.Slots[1].Key -notmatch 'DISPLAY[12]\|') "identity: a slot's key names its monitor's id, the same after renumbering [$($layN.Plan.Slots[1].Key)]"
    # (a remembered place on monitor A: found by its id after renumbering, moved with the monitor, not used when it changed size)
    $profI = Join-Path $root 'idseat\profileB'
    $kA = $layW.Plan.Slots[1].Key
    Save-KitLocalPlaces $profI @(@{ Key = $kA; Rect = @(2100, 100, 1280, 720); Full = $false; MonitorRect = @(1920, 0, 2560, 1440); Dpi = 96; MonitorId = $idA })
    $layR = Get-KitLocalLayout 2 -Monitors $now -Kit $kitI -Profiles @('', $profI)
    Check ($layR.Plan.Slots[1].Own -and ($layR.Rects[1] -join ',') -eq '180,100,1280,720' -and $layR.Plan.Slots[1].Monitor -eq 1) "identity: its own place comes along with its monitor (renumbered and moved left) [$($layR.Rects[1] -join ',')]"
    $layU = Get-KitLocalLayout 2 -Monitors $gone -Kit $kitI -Profiles @('', $profI)
    Check (-not $layU.Plan.Slots[1].Own -and (Read-KitLocalPlaces $profI).Count -eq 1) 'identity: unplugged: the plan''s fallback, the entry kept'
    $layB = Get-KitLocalLayout 2 -Monitors $was -Kit $kitI -Profiles @('', $profI)
    Check ($layB.Plan.Slots[1].Own -and ($layB.Rects[1] -join ',') -eq '2100,100,1280,720' -and $layB.Plan.Slots[1].Monitor -eq 2) 'identity: plugged back: player 2 on that monitor again, at their own place'
    $resized = @((New-IdMonitor 1 $idB 0 1920 1080 $true), (New-IdMonitor 2 $idA 1920 3840 2160))
    $useS = Resolve-KitLocalOwnPlace (Read-KitLocalPlaces $profI)[0] $resized
    Check ($useS.Why -match 'changed size') "identity: its monitor changed size: not used, said why [$($useS.Why)]"
    $other = @((New-IdMonitor 1 $idB 0 1920 1080 $true), (New-IdMonitor 2 'other-id' 1920 2560 1440))
    $useP = Resolve-KitLocalOwnPlace (Read-KitLocalPlaces $profI)[0] $other
    Check ($useP.Monitor.Index -eq 2 -and $useP.By -eq 'place') 'identity: no monitor with its id: found by its monitor''s place as phase 1 (game and launcher ids differ), logged'
    # (an entry phase 1 keyed by the device name is taken over under the id key)
    $kName = Get-KitLocalSlotKey 2 'monitors' $layW.Plan.Slots[1] $was[1] -ByName
    Save-KitLocalPlaces $profI @(@{ Key = $kName; Rect = @(2000, 50, 1280, 720); Full = $false; MonitorRect = @(1920, 0, 2560, 1440); Dpi = 96; MonitorId = $idA })
    $layL = Get-KitLocalLayout 2 -Monitors $was -Kit $kitI -Profiles @('', $profI)
    $rdL = @(Read-KitLocalPlaces $profI)
    Check ($kName.Contains('\\.\DISPLAY2') -and $layL.Plan.Slots[1].Own -and $rdL.Count -eq 1 -and $rdL[0].Key -eq $kA) "identity: a place saved under the device name key (phase 1) is used and kept under the id key [$($rdL[0].Key)]"
    $logI = Read-File (Join-Path $kitI 'logs\local-coop.log')
    Check ($logI.Contains("monitor 2 id: $idA")) 'identity: the plan log names each monitor''s id (design N3: compare with window-now.txt monitor_id)'
    # (the setup window and saved setups keep the ids)
    $null = Save-KitLocalSetup $kitI @{ Players = 2; Split = $false; Layout = 'monitors'; Monitors = @('\\.\DISPLAY2', '\\.\DISPLAY1'); MonitorIds = @($idA, $idB); Share = 'side'; Fit = 'fill'; Looks = @() }
    $chS = Get-KitLocalChoice $kitI
    Check ($chS.MonitorIds[0] -eq $idA -and $chS.MonitorIds[1] -eq $idB -and (Get-KitLocalSetupStart $kitI).MonitorIds[0] -eq $idA) 'identity: Start saves local_monitor_ids beside local_monitors; the setup window starts with them'
    $null = Save-KitLocalSetup $kitI @{ Players = 2; Split = $false; Layout = 'monitors'; Monitors = @('\\.\DISPLAY2', '\\.\DISPLAY1'); Share = 'side'; Fit = 'fill'; Looks = @() }
    Check ((Read-File (Join-Path $kitI 'coop-options.ini')) -match '(?m)^local_monitor_ids = \r?$') 'identity: a caller without ids clears local_monitor_ids (an old id never stays with a new choice)'
    $lineI = ConvertTo-KitLocalPresetLine 'Desk' @{ Players = 2; Split = $false; Layout = 'monitors'; Monitors = @('\\.\DISPLAY2', '\\.\DISPLAY1'); MonitorIds = @($idA, ''); Share = 'side'; Fit = 'fill' }
    $preI = ConvertFrom-KitLocalPresetLine $lineI
    Check ($lineI -match ' \| ids=\S+$' -and $preI.Choice.MonitorIds[0] -eq $idA -and $preI.Choice.MonitorIds[1] -eq '' -and $preI.Choice.Monitors[0] -eq '\\.\DISPLAY2') "identity: a saved setup keeps its ids (ids=) [$lineI]"
    $lsText = Read-File (Join-Path $scripts 'local-setup.ps1')
    Check ($lsText.Contains('Find-KitLocalMonitor $Monitors $spec $sid') -and $lsText.Contains('MonitorIds = @($monIds | Select-Object -First $n)')) 'identity: the setup window finds each saved monitor by id and saves the chosen ones'' ids'
    $lcId = Read-File (Join-Path $scripts 'local-coop.ps1')
    Check ($lcId.Contains('EnumDisplayDevices(device, 0, ref dd, 1)') -and $lcId -match 'Id = \$\(if \(\$f\.Count -ge 12\)') 'identity: Windows'' monitor list carries the device interface path (EDD_GET_DEVICE_INTERFACE_NAME, as patch 0049)'
} finally {
    if (Test-Path -LiteralPath $root) {
        # (the junctions first: removing a junction leaves what it names)
        Get-ChildItem -LiteralPath (Join-Path $game 'local-players') -Directory -ErrorAction SilentlyContinue | ForEach-Object {
            Get-ChildItem -LiteralPath $_.FullName -Directory -Force | Where-Object { $_.Attributes -band [System.IO.FileAttributes]::ReparsePoint } |
                ForEach-Object { [System.IO.Directory]::Delete($_.FullName, $false) }
        }
        Remove-Item -LiteralPath $root -Recurse -Force -ErrorAction SilentlyContinue
    }
}
if ($failed) { Write-Host "$failed failed"; exit 1 }
Write-Host 'all passed'
