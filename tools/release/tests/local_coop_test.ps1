# Tests for local co-op (tools/release/kit/scripts/local-coop.ps1: 2 to 4 games on one PC from Start Squadala).
#   powershell -NoProfile -ExecutionPolicy Bypass -File tools\release\tests\local_coop_test.ps1
# A made-up game folder in %TEMP% (no game, nothing started): the players question, the instance folders (links, copies,
# each player's own files, a rebuilt file linked again), each player's files for the session (coop.ini, coop-player.ini
# with the controller kept when the player chose one, longshot_options.ini), the frame cap, the variables each game
# starts with, the windows' places, and that play.ps1 and the kit use it. Exits 1 when a check fails.
$ErrorActionPreference = 'Stop'
$release = Split-Path -Parent $PSScriptRoot
$scripts = Join-Path $release 'kit\scripts'
. (Join-Path $scripts 'local-coop.ps1')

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
    Remove-Item env:OOT_COOP_LOCAL_PLAYERS
    $liText = Read-File (Join-Path $scripts 'longshot-install.ps1')
    $fnAt = $liText.IndexOf('function Get-SquadalaV4LocalPlayers'); $fnEnd = $liText.IndexOf('function Invoke-SquadalaV4Start')
    $outside = $liText.Substring(0, $fnAt) + $liText.Substring($fnEnd)
    $outside = @($outside -split "`r?`n" | Where-Object { $_ -notmatch '^\s*#' }) -join "`n"   # (code, not comments)
    Check ($fnAt -ge 0 -and -not $outside.Contains('OOT_COOP_LOCAL_PLAYERS') -and $liText.Contains('$players = Get-SquadalaV4LocalPlayers $Kit -Ask:$AskLocal')) 'v4 (d): longshot-install.ps1 reads OOT_COOP_LOCAL_PLAYERS only in Get-SquadalaV4LocalPlayers'
    $playText = Read-File (Join-Path $scripts 'play.ps1')
    Check ($playText.Contains('Invoke-SquadalaV4Start $kit $v4 -Repair:$Repair -AskLocal:(-not $env:OOT_COOP_TEST_KIT -and $RestartOf -le 0)')) 'v4 (d): play.ps1 asks on v4 with the kit-mode and restart guard'
    $lsText = Read-File (Join-Path $scripts 'local-setup.ps1')
    Check ($lsText.Contains('$f.AcceptButton = $go') -and $lsText.Contains('$f.CancelButton = $alone') -and $lsText.Contains('$f.TopMost = $true; $f.Activate(); $f.TopMost = $false')) 'phase 2: the window: Enter = Start, Esc = Start alone, opens in front'
    $mkText = Read-File (Join-Path $release 'make_kit_hookshot.ps1')
    $kitList = if ($mkText -match '(?s)\$KitScripts = @\((.*?)\)\r?\n') { $Matches[1] } else { '' }
    # (every file of the kit's scripts\ a kit script names on a line with $PSScriptRoot: Join-Path $PSScriptRoot 'x.ps1', a
    # foreach ($f in 'a.ps1', 'b.ps1') { . (Join-Path $PSScriptRoot $f) } list, a .py/.txt/.cmd it reads or runs)
    $loaded = @(Get-ChildItem -LiteralPath $scripts -Filter '*.ps1' | ForEach-Object { (Read-File $_.FullName) -split "`r?`n" } | Where-Object { $_ -match '\$PSScriptRoot' } |
        ForEach-Object { [regex]::Matches($_, '''([\w.-]+\.(ps1|py|txt|cmd))''') | ForEach-Object { $_.Groups[1].Value } } | Sort-Object -Unique | Where-Object { Test-Path -LiteralPath (Join-Path $scripts $_) })
    Check ($loaded -contains 'longshot-install.ps1' -and $loaded -contains 'apply_patch.py') "kit lists: the pin sees foreach lists and non-.ps1 loads ($($loaded.Count) files)"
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
    foreach ($f in @('kit-paths.ps1', 'play.ps1', 'problem-send.ps1', 'hookshot-build.ps1', 'start.ps1')) {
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
    # hookshot-build.ps1's copy from another kit's game: its command as written, run on this game folder.
    $hb = Read-File (Join-Path $scripts 'hookshot-build.ps1')
    $line = @($hb -split "`r?`n" | Where-Object { $_ -match '^\s*& robocopy \$from \$Out /E /R:1' })
    Check ($line.Count -eq 1 -and $line[0].Contains('/XD @xdPlayers') -and $line[0].Contains('coop-player.ini')) 'kit build copy: the local and Nucleus players'' folders left out'
    Check ($hb -match "\`$xdPlayers = @\('local-players', 'nucleus-players'\)") 'kit build copy: both folders named'
    Check ($hb -match "\`$xd = @\([^)]*'local-players', 'nucleus-players'\)") 'kit build copy from the game cache: both folders left out too'
    $copy = Join-Path $root 'copied-game'
    $from = $game; $Out = $copy
    $xdPlayers = @('local-players', 'nucleus-players') | ForEach-Object { Join-Path $from $_ }
    & robocopy $from $Out /E /R:1 /W:1 /NFL /NDL /NJH /NJS /NP /XD @xdPlayers /XF coop.ini coop-options.ini coop-player.ini *.log *_log.txt | Out-Null
    Check ($LASTEXITCODE -lt 8 -and (Test-Path (Join-Path $copy 'romfs\a.txt')) -and -not (Test-Path (Join-Path $copy 'local-players'))) "kit build copy: the game copied, local-players not (robocopy $LASTEXITCODE)"
    # start.ps1's move of the whole kit: no folder link followed, the players' own files kept.
    $st = Read-File (Join-Path $scripts 'start.ps1')
    Check ($st -match '& robocopy \$kit \$to /E /XJD') 'kit move: robocopy /XJD (no folder link followed)'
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
    $env:LICHII_COOP_PAD = 'auto'; $env:LICHII_COOP_COLOR = 'red'
    $script:KitLocalPlayer1Color = 'red'
    Set-KitLocalEnvironment 1 27561 'pw' 30
    Check ($env:OOT_COOP_LOCAL_HOST -eq '27561:pw' -and $env:LICHII_COOP_PAD -eq '1' -and $env:LICHII_COOP_KEYBOARD -eq 'focus') 'game 1: hosts, pad 1 and the keyboard'
    Check ($env:HOS_FULLSCREEN -eq '0' -and $env:HOS_FPS_MAX -eq '30' -and $env:LICHII_COOP_COLOR -eq 'red' -and -not $env:HOS_WINDOW_NOACTIVATE) 'game 1: a window, the cap, its colour, takes the focus'
    Set-KitLocalEnvironment 1 27561 'pw' 0
    Check (-not $env:HOS_FPS_MAX -and $env:HOS_FULLSCREEN -eq '0') 'game 1 with no local_fps: no cap of ours (the player''s own)'
    Set-KitLocalEnvironment 3 27561 'pw' 30
    Check (-not $env:OOT_COOP_LOCAL_HOST -and -not $env:LICHII_COOP_PAD -and -not $env:LICHII_COOP_KEYBOARD -and -not $env:LICHII_COOP_COLOR) 'game 3: no host, its controller and colour from its coop-player.ini (not player 1''s)'
    Check ($env:HOS_WINDOW_NOACTIVATE -eq '1' -and -not $env:HOS_FPS_MAX) 'game 3: opens behind (its cap is in its own options file)'
    # (row 301: each game's window shape, Hookshot patch 0047's switches; none given: none set, none left from before)
    Check (-not $env:HOS_ASPECT -and -not $env:HOS_OUTPUT_RES -and -not $env:HOS_WINDOW_SIZE) 'game 3 with no shape: the game''s own picture'
    Set-KitLocalEnvironment 2 27561 'pw' 0 @{ HOS_ASPECT = '1904:2048'; HOS_OUTPUT_RES = '1904x2048'; HOS_WINDOW_SIZE = '1269x1365'; OutputSet = 'system/graphics:output_res=1904x2048' }
    Check ($env:HOS_ASPECT -eq '1904:2048' -and $env:HOS_OUTPUT_RES -eq '1904x2048' -and $env:HOS_WINDOW_SIZE -eq '1269x1365' -and $env:HOS_WINDOW_NOACTIVATE -eq '1') 'game 2: starts with its window''s shape and size'
    # (patch-v4 0029: the v4 game's size is LONGSHOT_SET's output_res, beside the session's own entries; OutputSet is no variable)
    Check ("$env:LONGSHOT_SET" -match '(^|,)system/graphics:output_res=1904x2048(,|$)' -and "$env:LONGSHOT_SET" -match 'skip_title_screen=0' -and -not $env:OutputSet) "v4 0029: game 2's LONGSHOT_SET holds its window's output_res next to the session's entries ($env:LONGSHOT_SET)"
    Set-KitLocalEnvironment 3 27561 'pw' 0
    Check ("$env:LONGSHOT_SET" -notmatch 'output_res') "v4 0029: the next game does not keep the one before's output_res ($env:LONGSHOT_SET)"
    Check (-not $env:HOS_ASPECT -and -not $env:HOS_OUTPUT_RES -and -not $env:HOS_WINDOW_SIZE) 'the next game: the shape of the one before is not kept'
    # (row 325: every game of the session starts its Field of view at 150%, Hookshot patch 0048's HOS_FOV_DEFAULT)
    $fovs = @()
    foreach ($pl in 1, 2, 4) { Set-KitLocalEnvironment $pl 27561 'pw' 0; $fovs += "$env:HOS_FOV_DEFAULT" }
    Check (($fovs -join ',') -eq '150,150,150') "row 325: games 1, 2 and 4 start with HOS_FOV_DEFAULT=150 ($($fovs -join ','))"
    foreach ($k in $script:KitLocalRunKeys) { Remove-Item "env:$k" -ErrorAction SilentlyContinue }
    Check (-not $env:HOS_FOV_DEFAULT) 'row 325: HOS_FOV_DEFAULT is put back with the other run variables (a game started alone after it: none)'
    $lcText = Read-File (Join-Path $scripts 'local-coop.ps1')
    Check (-not ($lcText -match "KitLocalKeys \+ @\('OOT_COOP_LOCAL_HOST'.*\{ \`$saved")) 'the starts put back every variable of KitLocalRunKeys (one list)'
    foreach ($k in 'HOS_ASPECT', 'HOS_OUTPUT_RES', 'HOS_WINDOW_SIZE', 'HOS_FOV_DEFAULT', 'HOS_FULLSCREEN', 'OOT_COOP_LOCAL_HOST') { Check ($script:KitLocalRunKeys -contains $k) "the starts put back $k" }

    # --- Longshot v4 (design-longshot4-ui 0048 + 0028): LONGSHOT_SET's Field of view, Skip title screen off for the run ---
    Check ($script:KitLocalRunKeys -contains 'LONGSHOT_SET') 'v4: the starts put back LONGSHOT_SET'
    Check (-not ($script:KitLocalRunKeys -contains 'HOS_SYSTEM_MODS_OFF')) 'v4 0028: no system mod turned off (Skip opening stays the player''s)'
    Check ((Add-KitEnvEntry '' 'skip-title') -eq 'skip-title') 'v4: a list with one entry'
    Check ((Add-KitEnvEntry 'discord, skip-title' 'skip-title') -eq 'discord,skip-title') 'v4: an entry already there is not doubled, the player''s kept'
    Check ((Add-KitEnvEntry 'system/fov:field_of_view=90,system/cheats:debug_tools=1' 'system/fov:field_of_view=150') -eq 'system/cheats:debug_tools=1,system/fov:field_of_view=150') 'v4: a LONGSHOT_SET entry for the same mod:key is replaced, the others kept'
    $prof = Join-Path $root 'v4-profile'
    Check ((Get-KitLocalFovRunSet '') -eq 'system/fov:field_of_view=150') 'v4 0048: no profile (system mods at their defaults): Field of view 150'
    Check ((Get-KitLocalFovRunSet $prof) -eq 'system/fov:field_of_view=150') 'v4 0048: no settings.toml yet: Field of view 150'
    Write-File (Join-Path $prof 'settings\settings.toml') "[`"system/graphics`"]`nvsync = `"on`"`nfield_of_view = 120`n"
    Check ((Get-KitLocalFovRunSet $prof) -eq 'system/fov:field_of_view=150') 'v4 0048: a field_of_view under another mod''s table is not the Field of view'
    Write-File (Join-Path $prof 'settings\settings.toml') "[`"system/graphics`"]`nvsync = `"on`"`n`r`n[`"system/fov`"]`r`nfield_of_view = 120`r`n[lines]`npad_a = `"1,2`"`n"
    Check ((Get-KitLocalFovRunSet $prof) -eq '') 'v4 0048: the player chose 120%: no LONGSHOT_SET entry (their choice wins)'
    Write-File (Join-Path $prof 'settings\settings.toml') "[`"system/fov`"]`nfield_of_view = 100 # kept`n"
    Check ((Get-KitLocalFovRunSet $prof) -eq 'system/fov:field_of_view=150') 'v4 0048: the row''s own 100%: Field of view 150'
    $was = $script:KitLocalListsAtLoad
    $script:KitLocalListsAtLoad = @{ LONGSHOT_SET = 'system/cheats:debug_tools=1,system/skip-title:skip_title_screen=1' }
    Set-KitLocalEnvironment 2 27561 'pw' 0
    Check ($env:LONGSHOT_SET -eq 'system/cheats:debug_tools=1,system/skip-title:skip_title_screen=0,system/fov:field_of_view=150') "v4 0048 + 0028: a game of the session starts with Skip title screen off and the Field of view entry, the player's other entries kept ($env:LONGSHOT_SET)"
    Check (-not $env:HOS_SYSTEM_MODS_OFF) 'v4 0028: no system mod turned off'
    Write-File (Join-Path $prof 'settings\settings.toml') "[`"system/fov`"]`nfield_of_view = 130`n"
    Set-KitLocalEnvironment 1 27561 'pw' 0 @{} $prof
    Check ($env:LONGSHOT_SET -eq 'system/cheats:debug_tools=1,system/skip-title:skip_title_screen=0') "v4 0048: game 1 whose player chose 130%: no Field of view entry, Skip title screen still off ($env:LONGSHOT_SET)"
    $script:KitLocalListsAtLoad = @{ LONGSHOT_SET = $null }
    Set-KitLocalEnvironment 1 27561 'pw' 0 @{} $prof
    Check ($env:LONGSHOT_SET -eq 'system/skip-title:skip_title_screen=0') "v4 0028: no entries of the player's: Skip title screen off alone ($env:LONGSHOT_SET)"
    $script:KitLocalListsAtLoad = $was
    foreach ($k in $script:KitLocalRunKeys) { Remove-Item "env:$k" -ErrorAction SilentlyContinue }
    $playText = Read-File (Join-Path $scripts 'play.ps1')
    Check ($playText -match "if \(\`$Mode -in 'host', 'join', 'change'\) \{[^}]*Set-KitSessionLists") 'v4 0028: play.ps1''s Host and Join starts turn Skip title screen off for the run'
    Check ($lcText -match '(?s)LICHII_COOP_LOCAL_SPLIT = "\$Players".{0,400}Set-KitSessionLists -Fov') 'v4: split screen''s game starts with the same two lists'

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
    Check ($lay.Full[0] -and $lay.Full[1] -and $lay.Dpis[0] -eq 144 -and $lay.Clients[0][0] -eq 0 -and (Get-KitLocalPlayerShape $lay 1 $root).Count -eq 0) 'layouts: picture 16:9: no shape switches'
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
    Check ($lcText.Contains("@('fullscreen_monitor_id', '')") -and ([regex]::Matches($lcText, 'Get-KitLocalLayout \$Players -Kit \$Kit')).Count -eq 4) 'layouts: v3 games 2..N full screen where their window is; every start reads the plan'
    Check ((Read-File (Join-Path $release 'kit\coop-options.ini')) -match '(?m)^#\s*local_layout = monitors') 'coop-options.ini explains local_layout'
    # Review round 2: every start places through Set-KitLocalSlotWindow (v3 page games 2..N: full screen, free = no place);
    # the one Place call is inside Set-KitLocalWindowPlace (placed again when a DPI change moved the window).
    Check (([regex]::Matches($lcText, 'Set-KitLocalWindowPlace \$h ')).Count -eq 0 -and ([regex]::Matches($lcText, '\[KitLocalWin32\]::Place\(')).Count -eq 2 -and ([regex]::Matches($lcText, 'Set-KitLocalSlotWindow \$h \$rects\[\$who\[\$i\] - 1\] \$who\[\$i\] \$layout')).Count -eq 1) 'layouts: all starts place through Set-KitLocalSlotWindow; one placer'
    Check ((Test-KitLocalRectIs @(100, 0, 1060, 1040) @(100, 0, 960, 1040)) -and -not (Test-KitLocalRectIs @(100, 0, 1540, 1560) @(100, 0, 960, 1040)) -and (Test-KitLocalRectIs $null @(0, 0, 1, 1))) 'layouts: a window moved by a DPI change is seen (placed again)'
    Check ($lcText -match "placed again \(monitor scale\)") 'layouts: the place line says placed again'


    # --- The start, the kit and collect-logs use it ---
    $play = Read-File (Join-Path $scripts 'play.ps1')
    Check ($play.Contains("'local-coop.ps1'") -and $play.Contains('Read-KitLocalPlayers') -and $play.Contains('Start-KitLocalCoop')) 'play.ps1 asks and starts local co-op'
    Check ($play -match "Mode -eq 'title' -and -not \`$env:OOT_COOP_TEST_KIT") 'play.ps1 asks only at the kit''s own start, never in the autotest''s kit mode'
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
    Check ($global:r446.Pad -eq '1' -and $global:r446.Kb -eq 'focus' -and $global:r446.Full -eq '0' -and $global:r446.Fov -eq "$script:KitLocalFov") 'row 446: game 1 as Start Squadala starts it (controller 1, keyboard, a window, local FOV)'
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
    $null = @(Add-KitLocalCoop $kit (Join-Path $game 'longshot.exe') 3 27561 'pw-from-game' $s3.Id $result -Restart -Pause 0 6>$null)
    ${function:Restart-KitLocalHost} = $realRestart
    $script:KitLocalNotify = $null
    try { $s3.Kill() } catch { }
    $lostSaid = Read-File $result
    Check ($global:told446.Count -eq 1 -and $global:told446[0] -match 'did not start again' -and $global:told446[0] -match 'Start Squadala') "row 446: lost: the player is told on the screen ($($global:told446 -join ' | '))"
    Check ((Read-File (Join-Path $kit 'logs\local-coop.log')) -match 'game 1 closed to restart and did not start again') 'row 446: lost: the kit''s logs\local-coop.log says it (collect-logs takes logs\*.log)'
    Check ($lostSaid -match '(?m)^started=?$' -and $lostSaid -match '(?m)^failed=2,3?$') "row 446: lost: no game started without its host ($lostSaid)"
    $null = @(Add-KitLocalCoop $kit (Join-Path $game 'longshot.exe') 2 27561 'pw-from-game' $sleeper.Id $result -Restart -Pause 0 6>$null)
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
    Check ($null -eq (Start-KitLocalSplit $kit $exe1 2 -Launch (& $launchWith "on 2`n") -Close $close)) 'split screen: off with coop-options.ini local_split = off'
    Check ($global:splitLaunches -eq 0) 'split screen off: the game is not started for it'
    # Row 439: off by default (a local co-op start opens a window per player; the one-game split was never seen working in a
    # player's game, and players who pressed 2 said nothing happened). Only local_split = on tries it.
    Write-File (Join-Path $kit 'coop-options.ini') "color = red`r`n"
    Check (-not (Get-KitLocalSplitWanted $kit)) 'row 439: split screen off by default (no local_split line): a window per player'
    $global:splitLaunches = 0
    Check ($null -eq (Start-KitLocalSplit $kit $exe1 2 -Launch (& $launchWith "on 2`n") -Close $close) -and $global:splitLaunches -eq 0) 'row 439: no local_split line: no split game is started'
    Check ((Read-File (Join-Path $release 'kit\coop-options.ini')) -notmatch '(?m)^\s*local_split\s*=\s*on') 'row 439: the shipped coop-options.ini does not turn split screen on'
    Write-File (Join-Path $kit 'coop-options.ini') "color = red`r`nlocal_split = on`r`n"   # (the tests below: split screen asked for)
    Check (Get-KitLocalSplitWanted $kit) 'split screen: on with coop-options.ini local_split = on'
    Check ($null -eq (Start-KitLocalSplit $kit $exe1 1 -Launch (& $launchWith "on 2`n") -Close $close)) 'split screen: never for one player'
    Write-File $answerFile "failed: an old answer`n"
    $env:LICHII_COOP_PAD = 'kept'
    $env:LICHII_COOP_LOCAL_SPLIT = $null
    $g = Start-KitLocalSplit $kit $exe1 3 -PollMs 10 -Launch (& $launchWith "on 3`n") -Close $close
    Check ($null -ne $g -and $g.Closed -eq 0) 'split screen: "on 3" from the game: that one game plays, not closed'
    Check (-not $global:splitStale) 'split screen: an earlier start''s answer is taken away before the game starts'
    Check ($global:splitSeen['LICHII_COOP_LOCAL_SPLIT'] -eq '3') 'split screen: the game starts with LICHII_COOP_LOCAL_SPLIT=3'
    Check ($global:splitSeen['HOS_FOV_DEFAULT'] -eq '150') 'split screen: Field of view 150% (row 325)'
    Check (-not $global:splitSeen['LICHII_COOP_PAD'] -and -not $global:splitSeen['OOT_COOP_LOCAL_HOST'] -and -not $global:splitSeen['HOS_FULLSCREEN']) 'split screen: every controller, no session hosted, the player''s own full screen'
    Check ($env:LICHII_COOP_PAD -eq 'kept' -and -not $env:LICHII_COOP_LOCAL_SPLIT) 'split screen: the variables are put back after the start'
    $env:LICHII_COOP_PAD = $null
    Remove-Item -LiteralPath $answerFile -Force -ErrorAction SilentlyContinue
    $g = $null
    $fallback = Start-KitLocalSplit $kit $exe1 2 -PollMs 10 -Launch { $global:failedGame = New-FakeGame; [System.IO.File]::WriteAllText($answerFile, "failed: the maker made 0 of 1 layers`n"); $global:failedGame } -Close $close
    Check ($null -eq $fallback -and $global:failedGame.Closed -eq 1) 'split screen: "failed" from the game: it is closed, one window each instead'
    Remove-Item -LiteralPath $answerFile -Force -ErrorAction SilentlyContinue
    $fallback = Start-KitLocalSplit $kit $exe1 2 -WaitSeconds 1 -PollMs 50 -Launch { $global:silentGame = New-FakeGame; $global:silentGame } -Close $close
    Check ($null -eq $fallback -and $global:silentGame.Closed -eq 1) 'split screen: no answer (the module was not loaded at the set-up): closed, one window each'
    $fallback = Start-KitLocalSplit $kit $exe1 2 -WaitSeconds 5 -PollMs 10 -Launch { $global:goneGame = New-FakeGame; $global:goneGame.HasExited = $true; $global:goneGame } -Close $close
    Check ($null -eq $fallback -and $global:goneGame.Closed -eq 0) 'split screen: the game closed by itself: one window each, nothing to close'
    Check ((Read-KitLocalSplitAnswer $answerFile).State -eq 'none') 'split screen: no file is no answer'
    Check ((Read-File (Join-Path $scripts 'local-coop.ps1')) -match 'Start-KitLocalSplit \$Kit \$Exe \$Players') 'Start-KitLocalCoop tries split screen first'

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
    Check (([regex]::Matches($lc, 'Wait-KitLocalPastPrompts \$')).Count -ge 3) 'row crash-0433: Start-KitLocalCoop, the restarted game 1 and each further player of Add-KitLocalCoop wait for the prompts'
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
        $all = @(Start-KitLocalCoop $kit $exe508 $N -Pause 0 -Launch $launch508 -PlaceSeconds 1 -Settle 0 6>&1)
        @{ Text = (@($all | Where-Object { $_ -is [System.Management.Automation.InformationRecord] } | ForEach-Object { "$_" }) -join "`n")
           Games = @($all | Where-Object { $_ -isnot [System.Management.Automation.InformationRecord] }) }
    }
    $script:KitLocalProtectedOf = { param($k) '' }
    $script:KitLocalBlockEvents = { param($s) @() }
    # Round 2 (review-fix-local-coop-layouts-p2 item 2): the setup window's looks for player 1 (and 2) through the real
    # starts, fakes for the games. v3: Start-KitLocalCoop.
    $coopWas = Read-File (Join-Path $game 'coop.ini')
    $global:p1Colour = ''; $global:l508 = @(); $global:l508Dead = @()
    $launchLook = { param($exe, $p) if ($p -eq 1) { $global:p1Colour = "$env:LICHII_COOP_COLOR" }; & $launch508 $exe $p }
    Save-KitLocalSetup $kit @{ Players = 2; Split = $false; Layout = 'free'; Monitors = @(); Share = 'side'; Fit = 'fill'
        Looks = @(@{ Name = 'Ann'; Color = 'blue' }, @{ Name = 'Bo'; Color = 'purple' }, @{ Name = ''; Color = '' }, @{ Name = ''; Color = '' }) }
    [void](Start-KitLocalCoop $kit $exe508 2 -Pause 0 -Launch $launchLook -PlaceSeconds 1 -Settle 0 6>$null)
    $p2 = Join-Path $game 'local-players\player2'
    Check ((Read-File (Join-Path $game 'coop.ini')) -match '(?m)^name = Ann') 'round 2: v3 start: player 1''s window name is in game 1''s coop.ini'
    Check ((Read-File (Join-Path $kit 'coop-options.ini')) -match '(?m)^color = blue' -and $global:p1Colour -eq 'blue') "round 2: v3 start: player 1's window tunic is the kit's color and game 1 starts with it ($($global:p1Colour))"
    Check ((Read-File (Join-Path $p2 'coop.ini')) -match '(?m)^name = Bo' -and (Read-File (Join-Path $p2 'coop-player.ini')) -match '(?m)^color = purple') 'round 2: v3 start: player 2''s name in its coop.ini, its tunic in its coop-player.ini'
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
        Save-KitLocalSetup $kitV @{ Players = 2; Split = $true; Layout = 'free'; Monitors = @(); Share = 'side'; Fit = 'fill'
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
    $r = Invoke-Start508 3
    $t = $r.Text
    $pos = @('KEEP THIS WINDOW OPEN', 'game 1 of 3 started; waiting for it before game 2', 'game 2 of 3 started', 'all 3 games started',
        'placing the windows', 'windows placed', 'load your save') | ForEach-Object { $t.IndexOf($_) }
    Check (($pos | Where-Object { $_ -lt 0 }).Count -eq 0 -and (($pos | Sort-Object) -join ',') -eq ($pos -join ',')) "row 508: F1: keep-open line, game p of N, all started, placing, placed, then 'load your save' last ($($pos -join ','))"
    Check ($r.Games.Count -eq 3 -and ($global:l508 -join ',') -eq '1,2,3' -and @($script:KitLocalClosed).Count -eq 0) 'row 508: three games started, none closed'
    Check ($t -notmatch 'closed right after') 'row 508: a good start says nothing red'
    # (condition 2: game 1, the host, closed during its wait: nothing more is started, the start returns no game)
    $global:l508 = @(); $global:l508Dead = @(1)
    $r = Invoke-Start508 3
    Check (($global:l508 -join ',') -eq '1' -and $r.Games.Count -eq 0) "row 508: game 1 closed during its wait: games 2 and 3 are not started into a dead host ($($global:l508 -join ','))"
    Check ($r.Text -match 'game 1 \(the host\) closed right after its start \(exit code 3\)' -and $r.Text -match 'no other game was started' -and $r.Text -notmatch 'load your save') 'row 508: the host closing is said in red (with its exit code), no "load your save"'
    Check ((Read-File (Join-Path $kit 'logs\local-coop.log')) -match 'game 1 \(the host\) closed right after its start') 'row 508: the host closing is in logs\local-coop.log'
    Check (@($script:KitLocalClosed) -contains 1) 'row 508: play.ps1 sees the closed host'
    # (a game p > 1 closed during its wait: said at once, the next one still starts)
    $global:l508 = @(); $global:l508Dead = @(2)
    $r = Invoke-Start508 3
    Check (($global:l508 -join ',') -eq '1,2,3' -and $r.Text.IndexOf('game 2 closed right after') -lt $r.Text.IndexOf('game 3 of') -or (($global:l508 -join ',') -eq '1,2,3' -and $r.Text.IndexOf('game 2 closed right after') -ge 0 -and $r.Text.IndexOf('game 2 closed right after') -lt $r.Text.IndexOf('all 3 games started'))) 'row 508: game 2 closed during its wait: said at once, game 3 still starts'
    Check ((@($script:KitLocalClosed) -join ',') -eq '2' -and ([regex]::Matches($r.Text, 'game 2 closed right after')).Count -eq 1) "row 508: game 2 listed closed once ($(@($script:KitLocalClosed) -join ','))"
    # (the last game closed at its start: not a placed window; found by the settle re-check)
    $global:l508 = @(); $global:l508Dead = @(3)
    $r = Invoke-Start508 3
    Check ((@($script:KitLocalClosed) -join ',') -eq '3' -and $r.Text -match 'game 3 closed right after its start' -and $r.Text -notmatch '3 of 3 windows placed') 'row 508: game 3 closed at its start: said in red, never "3 of 3 windows placed"'
    Check ($r.Text -match [regex]::Escape('local-players\player3\logs\longshot_log.txt')) 'row 508: the red line names the closed game''s log'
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
    $script:KitLocalBlockEvents = { param($s) @() }
    $global:l508 = @(); $global:l508Dead = @()
    $script:KitLocalProtectedOf = { param($k) 'C:\Users\someone\Desktop' }
    $r = Invoke-Start508 2
    Check ($r.Text -match 'Controlled folder access \(Windows Security\) protects C:\\Users\\someone\\Desktop' -and $r.Text -match [regex]::Escape('local-players\player2\longshot.exe')) 'row 508: kit in a protected folder: one yellow line naming the extra games'' exes'
    $script:KitLocalProtectedOf = $null
    $cfaBefore = $env:OOT_COOP_WC_CFA
    $env:OOT_COOP_WC_CFA = '0'
    Check ((Get-KitLocalProtected (Join-Path $env:USERPROFILE 'Desktop\kit')) -eq '') 'row 508: Controlled folder access off: no line (windows-checks Get-WcProtectedFolder)'
    $env:OOT_COOP_WC_CFA = '1'
    Check ((Get-KitLocalProtected (Join-Path $env:USERPROFILE 'Desktop\kit')) -eq (Join-Path $env:USERPROFILE 'Desktop')) 'row 508: Controlled folder access on, kit on the Desktop: the protected folder'
    Check ((Get-KitLocalProtected $kit) -eq '') 'row 508: Controlled folder access on, kit in a folder it does not protect: no line'
    $env:OOT_COOP_WC_CFA = $cfaBefore
    $script:KitLocalProtectedOf = { param($k) '' }
    # (condition 3: the exit code is kept: the Handle is taken at the start)
    $ec = Start-KitLocalGame 'x' 2 { param($e, $p) Start-Process -FilePath 'powershell.exe' -ArgumentList '-NoProfile', '-Command', 'Start-Sleep -Milliseconds 800; exit 7' -WindowStyle Hidden -PassThru }
    [void]$ec.WaitForExit(30000)
    Check ((Get-KitLocalExitCode $ec) -eq '7') "row 508: condition 3: the exit code of a started game is read after it exits ($(Get-KitLocalExitCode $ec))"
    $lc508 = Read-File (Join-Path $scripts 'local-coop.ps1')
    Check (([regex]::Matches($lc508, 'Start-KitLocalGame \$exeN \$p \$Launch')).Count -eq 2 -and $lc508.Contains('$null = $g.Handle')) 'row 508: condition 3: both launchers start games through Start-KitLocalGame (Handle taken)'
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
    # (review-504 s12: the result is written right after the starts, BEFORE the settle: the page's 60 s answer is not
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
    # (a restarted game 1 that closes during its wait: nothing more is started, the player is told)
    $global:told508 = @()
    $script:KitLocalNotify = { param($t) $global:told508 += $t }
    $realRestart = ${function:Restart-KitLocalHost}
    ${function:Restart-KitLocalHost} = { param($Exe, $HostPid) @{ State = 'restarted'; Game = [pscustomobject]@{ HasExited = $true; Id = 0; ExitCode = 5 }; Why = ''; Since = (Get-Date) } }
    $global:l508 = @()
    $null = @(Add-KitLocalCoop $kit $exe508 3 27561 'pw508' 4242 $res508 -Restart -Pause 0 -Launch $launch508 -Settle 0 -PlaceSeconds 1 6>$null)
    ${function:Restart-KitLocalHost} = $realRestart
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
    $play508 = Read-File (Join-Path $scripts 'play.ps1')
    Check ($play508 -match 'KitLocalClosed\)\.Count\) \{[\s\S]{0,300}Wait-AnyKey 60' -and $play508 -match 'if \(-not \$games\) \{ exit 1 \}') 'row 508: play.ps1 keeps the window open when a game closed (a good start still exits 0 at once)'
    # --- Phase 3: controller claim (design-local-coop-layouts; local-pads.ps1) ---
    Initialize-KitLocalPadTypes
    $ks = [KitLocalPadTable]::KeyStart()
    Check ($ks -eq [uint64]1469598103934665603 -and ([KitLocalPadTable]::KeyAdd($ks, [Text.Encoding]::ASCII.GetBytes('a'))).ToString('x16') -eq '44bd8ad473cd9906' -and ([KitLocalPadTable]::KeyAdd($ks, [Text.Encoding]::ASCII.GetBytes('foobar'))).ToString('x16') -eq '88fad7c0a8ff07f2') 'phase 3: the key hash is pad_numbers.h''s FNV-1a 64 with its own start value (the vectors test_pad_numbers.py checks on the header)'
    Check ((ConvertTo-KitLocalPadText ([KitLocalPadTable]::Key('abc'))) -eq 'a37e62cac8a7390c') 'phase 3: a pad key = "path" + its SDL path + twins 0 (pad_sdl.c pad_number_key; the vector test_pad_numbers.py checks)'
    $tw = [KitLocalPadTable]::Keys([uint64[]]@(5, 5, 6))
    Check ($tw[0] -eq [KitLocalPadTable]::KeyTwin(5, 0) -and $tw[1] -eq [KitLocalPadTable]::KeyTwin(5, 1) -and $tw[2] -eq [KitLocalPadTable]::KeyTwin(6, 0)) 'phase 3: two pads with one key: the second adds 1 (pad_number_key twins)'
    $p50 = Read-File (Join-Path $release '..\..\hookshot\patches\0050-coop-pad-numbers.patch')
    $p29 = Read-File (Join-Path $release '..\..\hookshot\patches-v4\0029-coop-v4-pads-split.patch')
    $lpText = Read-File (Join-Path $scripts 'local-pads.ps1')
    $same = $true
    foreach ($pt in $p50, $p29) {
        foreach ($s in 'HOS_PAD_NUMBERS_MAGIC 0x50414431u', 'HOS_PAD_NUMBERS_GAMES 32', 'HOS_PAD_NUMBERS_ENTRIES 32', 'HOS_PAD_NUMBERS_TOP 8', 'L"Local\\SquadalaPadNumbers.1"', 'L"Local\\SquadalaPadNumbers.lock"', 'h = hos_pad_key_add(h, "path", 4);') { if (-not $pt.Contains($s)) { $same = $false } }
    }
    Check ($same -and $lpText.Contains('"Local\\SquadalaPadNumbers.1"') -and $lpText.Contains('"Local\\SquadalaPadNumbers.lock"') -and [KitLocalPadTable]::Magic -eq 0x50414431 -and [KitLocalPadTable]::Size -eq 648) 'phase 3: the launcher uses the games'' table (name, mutex, layout of patch 0050 / v4 0029)'
    # the table on a fake byte[]: the launcher (pid 100) claims B then A; a game (pid 200) opening A then B gets the same numbers
    $t = New-Object byte[] 648
    [void][KitLocalPadTable]::Ready($t)
    $gl = [KitLocalPadTable]::Join($t, 100, $null)
    $nB = [KitLocalPadTable]::Take($t, $gl, 22); $nA = [KitLocalPadTable]::Take($t, $gl, 11)
    $gg = [KitLocalPadTable]::Join($t, 200, $null)
    $gA = [KitLocalPadTable]::Take($t, $gg, 11); $gB = [KitLocalPadTable]::Take($t, $gg, 22)
    Check ($gl -eq 0 -and $gg -eq 1 -and $nB -eq 1 -and $nA -eq 2 -and $gB -eq 1 -and $gA -eq 2) "phase 3: table: the claimed pad keeps the launcher's number in a game that opens it later ($nB/$nA, game $gB/$gA)"
    Check ([KitLocalPadTable]::OpenByOther($t, $gl, 22) -and -not [KitLocalPadTable]::OpenByOther($t, $gl, 33)) 'phase 3: table: the launcher sees a game holding its key (the N2 check)'
    [KitLocalPadTable]::Leave($t, $gl)
    Check ([KitLocalPadTable]::Take($t, $gg, 33) -eq 3 -and [KitLocalPadTable]::Pid($t, 0) -eq 0 -and [KitLocalPadTable]::Take($t, $gg, 22) -eq 1) 'phase 3: table: the launcher leaves, the game keeps the numbers; a new pad takes 3'
    $dead = New-Object byte[] 648; [void][KitLocalPadTable]::Ready($dead)
    $g0 = [KitLocalPadTable]::Join($dead, 300, $null); [void][KitLocalPadTable]::Take($dead, $g0, 44)
    $g1 = [KitLocalPadTable]::Join($dead, 400, [Func[uint32, bool]] { param($p) $p -ne 300 })
    Check ($g1 -eq 0 -and [KitLocalPadTable]::Take($dead, $g1, 55) -eq 1) 'phase 3: table: a launcher that ended without leaving is cleared by the next one in'
    # who plays with what, and the Problems, per fake pad count
    $k1 = [uint64]11; $k2 = [uint64]22; $k3 = [uint64]33
    $pr = @{}
    foreach ($c in 0..3) { $pr[$c] = @((Get-KitLocalPadAssign @() @(@($k1, $k2, $k3) | Select-Object -First $c) 3).Problems) }
    Check ($pr[0].Count -eq 2 -and $pr[1].Count -eq 2 -and $pr[2].Count -eq 1 -and $pr[2][0] -like 'Player 3 has no controller*' -and $pr[3].Count -eq 0) "phase 3: Problems per pad count for 3 players (0: $($pr[0].Count), 1: $($pr[1].Count), 2: $($pr[2] -join ' '), 3: $($pr[3].Count)); player 1 always has the keyboard"
    Check (@((Get-KitLocalPadAssign @() $null 4).Problems).Count -eq 0) 'phase 3: no SDL (pads not known): no pad Problems, controller N = player N'
    $as = Get-KitLocalPadAssign @((ConvertTo-KitLocalPadText $k2)) @($k1, $k2) 2
    Check ($as.Players[0].Kind -eq 'claimed' -and $as.Players[0].Key -eq $k2 -and $as.Players[1].Kind -eq 'given' -and $as.Players[1].Key -eq $k1 -and -not $as.Problems) 'phase 3: player 1 claims the second pad; player 2 gets the other'
    $as = Get-KitLocalPadAssign @('keyboard') @($k1) 2
    Check ($as.Players[0].Kind -eq 'keyboard' -and $as.Players[1].Key -eq $k1 -and -not $as.Problems) 'phase 3: player 1 on keyboard + mouse; the one pad is player 2''s'
    $as = Get-KitLocalPadAssign @('', (ConvertTo-KitLocalPadText $k3)) @($k1) 2
    Check (@($as.Problems | Where-Object { $_ -like "Player 2's controller is not plugged in*" }).Count -eq 1) 'phase 3: a claimed pad not plugged in is a Problem'
    # the start: saved claims -> each player's number from the (fake) shared table, held until the windows are placed
    $nl = "`r`n"
    $padKit = Join-Path $root 'padkit'
    Write-File (Join-Path $padKit 'coop-options.ini') "local_layout = auto$nl"
    $script:fakeTable = New-Object byte[] 648
    $fakeShared = { param($f) [void][KitLocalPadTable]::Ready($script:fakeTable); $g = [KitLocalPadTable]::Join($script:fakeTable, 4242, $null); & $f $script:fakeTable $g; $true }
    [void](Enter-KitLocalPads $padKit 2 '' $fakeShared @($k1, $k2))
    Check ($null -eq $script:KitLocalPadOf -and $null -eq (Get-KitLocalPadNumber 2)) 'phase 3: no local_pads = no claim, today''s numbering (nothing loaded)'
    Save-KitLocalSetup $padKit @{ Players = 2; Split = $false; Layout = 'auto'; Monitors = @(); Share = 'side'; Fit = 'fill'; Looks = @(); Pads = @((ConvertTo-KitLocalPadText $k2), '') }
    $pini = Read-File (Join-Path $padKit 'coop-options.ini')
    Check ($pini -match '(?m)^local_pads = 0000000000000016\r?$' -and @((Get-KitLocalSetupStart $padKit).Pads)[0] -eq '0000000000000016') "phase 3: the window's claims saved as local_pads (hex keys, no path) and read back"
    $script:fakeTable = New-Object byte[] 648
    $said = @(Enter-KitLocalPads $padKit 2 '' $fakeShared @($k1, $k2))
    Check ((Get-KitLocalPadNumber 1) -eq '1' -and (Get-KitLocalPadNumber 2) -eq '2' -and ($said -join ' ') -match 'player 1 = controller 1 \(claimed\), key 0000000000000016') "phase 3: start: player 1's claimed second pad is controller 1 ($($said -join ' '))"
    $gp = [KitLocalPadTable]::Join($script:fakeTable, 5151, $null)
    Check ([KitLocalPadTable]::Take($script:fakeTable, $gp, $k1) -eq 2 -and [KitLocalPadTable]::Take($script:fakeTable, $gp, $k2) -eq 1) 'phase 3: owner check: a game opening both pads gives the claimed one number 1 (game 1 reads it)'
    $pinst = Join-Path $root 'padplayer2'
    Write-File (Join-Path $pinst 'coop-player.ini') "LICHII_COOP_PAD = 5$nl"
    Write-KitLocalPlayer $pinst $padKit 2 27560 'pw' 0
    Set-KitLocalEnvironment 1 27560 'pw' 0
    Check ((Read-File (Join-Path $pinst 'coop-player.ini')) -match 'LICHII_COOP_PAD\s*=\s*2' -and $env:LICHII_COOP_PAD -eq '1') 'phase 3: the claimed numbers go to LICHII_COOP_PAD (player 2''s coop-player.ini over its own 5, game 1''s variable)'
    $ex = @(Exit-KitLocalPads $padKit $fakeShared)
    Check (($ex -join ' ') -match 'use the launcher''s controller keys' -and [KitLocalPadTable]::Pid($script:fakeTable, 0) -eq 0) "phase 3: after placing, the launcher checks the keys and leaves the table ($($ex -join ' '))"
    # the games opened other keys (N2 differs): said, and the next start claims by order
    $script:fakeTable = New-Object byte[] 648
    [void](Enter-KitLocalPads $padKit 2 '' $fakeShared @($k1, $k2))
    $go = [KitLocalPadTable]::Join($script:fakeTable, 6161, $null); [void][KitLocalPadTable]::Take($script:fakeTable, $go, 99)
    $ex = @(Exit-KitLocalPads $padKit $fakeShared)
    Check (($ex -join ' ') -match 'other keys' -and (Test-KitLocalPadsByOrder $padKit)) 'phase 3: N2: the games'' keys differ -> said, local_pads_by = order'
    [void](Enter-KitLocalPads $padKit 2 '' $fakeShared @($k1, $k2))
    Check ((Get-KitLocalPadNumber 1) -eq '2' -and (Get-KitLocalPadNumber 2) -eq '1' -and -not $script:KitLocalPadHeld) 'phase 3: by order: the claimed second pad is "controller 2 as plugged in", no table held'
    Write-File (Join-Path $padKit 'coop-options.ini') "local_layout = auto$($nl)local_pads = keyboard,$(ConvertTo-KitLocalPadText $k1)$nl"
    $script:fakeTable = New-Object byte[] 648
    [void](Enter-KitLocalPads $padKit 2 '' $fakeShared @($k1))
    Set-KitLocalEnvironment 1 27560 'pw' 0
    Check ($env:LICHII_COOP_PAD -eq 'none' -and (Get-KitLocalPadNumber 2) -eq '1') 'phase 3: player 1 on keyboard + mouse: LICHII_COOP_PAD = none; player 2 has controller 1'
    [void](Exit-KitLocalPads $padKit $fakeShared -Quiet)
    # L / scripted 2|3|4: the pad Problems come with the layout's (a fake reader with one pad)
    function Open-KitLocalPadReader([string]$Game = '') { $true }
    function Get-KitLocalPadList([int]$Settle = 0) { , @([pscustomobject]@{ Key = [uint64]11; Name = 'Pad'; A = $false; Order = 1 }) }
    function Close-KitLocalPadReader { }
    Write-File (Join-Path $padKit 'coop-options.ini') "local_layout = auto$nl"
    $oneMon = @(@{ Index = 1; Name = '\\.\DISPLAY1'; Primary = $true; Rect = @(0, 0, 1920, 1080); Work = @(0, 0, 1920, 1040); Dpi = 96 })
    $script:KitLocalPadGame = ''
    $noGame = @(Get-KitLocalProblems $padKit 3 $oneMon)
    $script:KitLocalPadGame = 'game'
    $withPads = @(Get-KitLocalProblems $padKit 3 $oneMon)
    Check (-not @($noGame | Where-Object { $_ -like '*controller*' }) -and @($withPads | Where-Object { $_ -like 'Player 3 has no controller*' }).Count -eq 1) "phase 3: L checks the controllers first: 'Player 3 has no controller' ($($withPads -join ' | '))"
    $script:KitLocalPadGame = ''
    . (Join-Path $scripts 'local-pads.ps1')   # (the real reader back)
    $lsPads = Read-File (Join-Path $scripts 'local-setup.ps1')
    Check ($lsPads.Contains("'press A'") -and $lsPads.Contains('Keyboard + mouse') -and $lsPads.Contains('Get-KitLocalPadAssign $c.Pads') -and $lsPads.Contains('Close-KitLocalPadReader')) 'phase 3: the window has a controller per player (press A, keyboard + mouse), its Problems, and closes the reader'
    $lcPads = Read-File (Join-Path $scripts 'local-coop.ps1')
    Check (([regex]::Matches($lcPads, 'Enter-KitLocalPads \$Kit \$Players')).Count -eq 2 -and ([regex]::Matches($lcPads, 'Set-KitLocalWindows [^\r\n]*\r?\n\s*\[void\]\(Exit-KitLocalPads \$Kit\)')).Count -eq 2) 'phase 3: both starts (0.13 and Longshot 4) claim before the games and leave once the windows are placed'
    Remove-Item env:LICHII_COOP_PAD -ErrorAction SilentlyContinue
    $script:KitLocalProtectedOf = $null; $script:KitLocalBlockEvents = $null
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
