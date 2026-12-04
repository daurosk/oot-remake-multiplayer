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
    Check ((Read-File $lpFile).Trim() -eq '3') 'players: the answer is written'
    Check ((Read-KitLocalPlayers $kit 1 $none @()) -eq 1) 'players: last answer 3, no answer this start -> 1 game (a start with no answer is 1, always)'
    Check ((Read-File $lpFile).Trim() -eq '3') 'players: no answer -> the file is not written'
    $enter = { & $key ([char]13) 'Enter' }.GetNewClosure()
    Check ((Read-KitLocalPlayers $kit 5 $enter @()) -eq 1) 'players: last answer 3, Enter -> 1 game'
    Check ((Read-File $lpFile).Trim() -eq '1') 'players: Enter is an answer of 1, written'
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
    Set-KitLocalEnvironment 2 27561 'pw' 0 @{ HOS_ASPECT = '1904:2048'; HOS_OUTPUT_RES = '1904x2048'; HOS_WINDOW_SIZE = '1269x1365' }
    Check ($env:HOS_ASPECT -eq '1904:2048' -and $env:HOS_OUTPUT_RES -eq '1904x2048' -and $env:HOS_WINDOW_SIZE -eq '1269x1365' -and $env:HOS_WINDOW_NOACTIVATE -eq '1') 'game 2: starts with its window''s shape and size'
    Set-KitLocalEnvironment 3 27561 'pw' 0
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
